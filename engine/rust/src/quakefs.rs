// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/quakefs.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// The file system: the searchpath list of gamedirs and mounted archives, the
// PAK and ZIP loaders, the FS_* file layer, the name-listing commands and the
// gamedir switch.  Three properties of the C original shape the port.
//
// 1. The client half calls symbols no dedicated binary has.  Host_ClearMemory,
//    CL_Disconnect, Draw_ReInit, TexMgr_NewGame, BGM_Stop, M_BuildBindList,
//    VID_Lock, Cmd_StartupScript, Con_ShowList and the client_state_t `cls` are
//    compiled into hexenwail and the web client and into nothing else, so a
//    direct reference here would be an undefined symbol in h2ded and hwsv --
//    one archive, one object, every extern must resolve everywhere (issue
//    #233).  Every such site is a small contiguous statement group and goes
//    through engine/rust/quakefs_target.c instead, which is C compiled per
//    target and may name them freely.  See the hook list at the bottom of that
//    file.  Cache_Flush/Cache_Alloc are deliberately NOT hooked: they are the
//    zone port's symbols now, defined in every binary, and flushing an empty
//    cache is a no-op, so the dedicated targets' compiled-out arms stay inert.
//
// 2. Six globals are exported and read by C outside this file:
//    fs_gamedir_nopath, gameflags, fs_filesize, file_from_pak, oem and
//    registered.  On every target except wasm32 they are `#[no_mangle]
//    static`s here; rustc emits those as local symbols in a wasm32 staticlib,
//    so there the storage is C's, in engine/rust/wasm_globals.c, exactly as
//    cmd_source and msg_readcount are handled.
//
// 3. pack_t and zippack_t embed a hashindex_t by value, so this module uses
//    the hashindex port's HashIndexC layout rather than restating it, and the
//    hashindex/cache_user_t types come from the ports that own them.
//
// The C's statement order is the contract and is kept literally: the search
// path is built in the order FS_Init builds it, Host_Game_f unwinds to
// fs_base_nomp_searchpaths rather than fs_base_searchpaths (uhexen2-5vb6), and
// the DEVELOPER-only diagnostics keep their text.

//
// 4. One asymmetry decides what crosses the boundary and what does not.
//    Rust can *call* a C-variadic function on stable but cannot *define* one.
//    So FS_MakePath_VA and FS_MakePath_VABUF -- variadic exports used by
//    thirteen C call sites -- stay C in engine/rust/quakefs_variadic.c, which
//    owns nothing but the va_list plumbing and asks this module for the buffer
//    and the base half; while va(), the rotating-buffer formatter, is called
//    from here directly, because calling it is an ordinary FFI call.  The same
//    file also keeps FS_ResolveCasePath, for a different reason: it reads
//    `struct dirent`, whose layout is the platform's and not the C standard's.
//    That file is per *build*, not per target, which is why it is not
//    quakefs_target.c.

use core::ffi::{c_char, c_int, c_long, c_uint, c_void};
use core::ffi::CStr;

use crate::cvar::CvarC;
use crate::hashindex::HashIndexC;
use crate::quakestore;
use crate::zone::CacheUserC;

//============================================================================
// constants
//============================================================================

/// `MAX_QPATH` from engine/hexen2/quakedef.h.
const MAX_QPATH: usize = 64;
/// `MAX_OSPATH` from common/q_stdinc.h: PATH_MAX, so per platform (#1205).
/// quakestore.rs holds the table.
const MAX_OSPATH: usize = quakestore::PATH_MAX;
/// `PAK_PATH_LENGTH` from common/pakfile.h -- a pak entry's name field.
const PAK_PATH_LENGTH: usize = 56;
/// `MAX_FILES_IN_PACK` from common/pakfile.h.
const MAX_FILES_IN_PACK: c_int = 2048;
/// `MAX_PK3_PER_DIR`, `MAX_FILES_IN_ZIP` and `MAX_ZIP_INFLATE` from quakefs.c.
const MAX_PK3_PER_DIR: usize = 64;
const MAX_FILES_IN_ZIP: c_int = 65536;
const MAX_ZIP_INFLATE: c_long = 64 * 1024 * 1024;
/// `MAX_LISTNAMES` from quakefs.c -- the tab-completion name buffer.
const MAX_LISTNAMES: usize = 256;
/// `MAX_MATCHES` from engine/h2shared/cmd.h:141 -- the cap the List* callers
/// pass into their completion buffer, so fillMatches stops at the same place.
const MAX_MATCHES: c_int = 128;
/// `MAX_PAKDATA` and `MAX_CONTENTDATA` from quakefs.c.
const MAX_PAKDATA: usize = 5;
const MAX_CONTENTDATA: usize = 7;

/// `IDPAKHEADER` from common/pakfile.h.
const IDPAKHEADER: u32 = (b'K' as u32) << 24 | (b'C' as u32) << 16 | (b'A' as u32) << 8 | (b'P' as u32);

/// `CVAR_ROM` from engine/h2shared/cvar.h -- the one cvar flag this file
/// applies, to the two read-only cvars it registers.  Spelled here rather than
/// borrowed from the cvar port, which gates its own copy on its feature.
const CVAR_ROM: c_uint = 1 << 6;

/// The game-data flags from engine/h2shared/quakefs.h.
const GAME_DEMO: c_uint = 1 << 0;
const GAME_OEM: c_uint = 1 << 1;
const GAME_OEM0: c_uint = 1 << 2;
const GAME_OEM2: c_uint = 1 << 3;
const GAME_REGISTERED: c_uint = 1 << 4;
const GAME_REGISTERED0: c_uint = 1 << 5;
const GAME_REGISTERED1: c_uint = 1 << 6;
const GAME_PORTALS: c_uint = 1 << 7;
const GAME_HEXENWORLD: c_uint = 1 << 8;
const GAME_OLD_CDROM0: c_uint = 1 << 9;
const GAME_OLD_CDROM1: c_uint = 1 << 10;
const GAME_OLD_DEMO: c_uint = 1 << 11;
const GAME_REGISTERED_OLD: c_uint = 1 << 12;
const GAME_OLD_OEM: c_uint = 1 << 13;
const GAME_OLD_OEM0: c_uint = 1 << 14;
const GAME_OLD_OEM2: c_uint = 1 << 15;
const GAME_MODIFIED: c_uint = 1 << 16;

/// `FS_ENT_*` from quakefs.h.
const FS_ENT_NONE: c_int = 0;
const FS_ENT_FILE: c_int = 1 << 0;
const FS_ENT_DIRECTORY: c_int = 1 << 1;

/// `LOADFILE_*` from quakefs.c:1912-1917: how a loaded file's buffer is
/// allocated.  Each variant names its own lifetime, and the port keeps them
/// distinct rather than unifying them -- the callers free or re-read them
/// differently, and the harness compares the bytes each returns.
const LOADFILE_ZONE: c_int = 0;
const LOADFILE_HUNK: c_int = 1;
const LOADFILE_TEMPHUNK: c_int = 2;
const LOADFILE_CACHE: c_int = 3;
const LOADFILE_STACK: c_int = 4;
const LOADFILE_MALLOC: c_int = 5;

/// The MakePath bases from common/filenames.h, as `FS_MakePath` takes them.
/// The numbers are positional in that enum and must match it.  Prefixed here
/// because the plain names are this file's own state (`fs_gamedir` and
/// friends) rather than the bases a path can be made against.
/// The values are quakefs.h:232-235, which orders them FS_BASEDIR,
/// FS_USERBASE, FS_GAMEDIR, FS_USERDIR -- not the "basedir, gamedir,
/// userdir, userbase" order the names suggest.  init_MakePath's switch is the
/// authority and this follows it, not the mnemonic.
const MAKEPATH_BASEDIR: c_int = 0;
const MAKEPATH_USERBASE: c_int = 1;
const MAKEPATH_GAMEDIR: c_int = 2;
const MAKEPATH_USERDIR: c_int = 3;

/// `MAX_FILES_IN_PACK` and `MAX_OSPATH` bounds the pack loader enforces.
const MAX_PAK_SIZE: c_long = 0x7FFFFFFF;

//============================================================================
// the shared layouts
//============================================================================

/// `dpackfile_t` from common/pakfile.h -- a pak directory entry, on disk and
/// in memory.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct PackFileC {
    pub name: [c_char; PAK_PATH_LENGTH],
    pub filepos: c_int,
    pub filelen: c_int,
}

/// `dpackheader_t` from common/pakfile.h.
#[repr(C)]
pub struct PackHeaderC {
    pub id: [c_char; 4],
    pub dirofs: c_int,
    pub dirlen: c_int,
}

/// `pakfiles_t` from quakefs.c.
#[repr(C)]
pub struct PakFilesC {
    pub name: [c_char; MAX_QPATH],
    pub filepos: c_int,
    pub filelen: c_int,
}

/// `pack_t` from quakefs.c.
#[repr(C)]
pub struct PackC {
    pub filename: [c_char; MAX_OSPATH],
    pub handle: *mut CFile,
    pub numfiles: c_int,
    pub files: *mut PakFilesC,
    pub hash: HashIndexC,
}

/// `zipfiles_t` from quakefs.c.
#[repr(C)]
pub struct ZipFilesC {
    pub name: [c_char; MAX_QPATH],
    pub index: c_uint,
    pub filelen: c_int,
    pub filepos: c_int,
}

/// `zippack_t` from quakefs.c.  `archive` is miniz's `mz_zip_archive`, which
/// stays C: the port only ever passes its address to `mz_*`.
#[repr(C)]
pub struct ZipPackC {
    pub filename: [c_char; MAX_OSPATH],
    pub handle: *mut CFile,
    pub archive: MzZipArchive,
    pub numfiles: c_int,
    pub files: *mut ZipFilesC,
    pub hash: HashIndexC,
}

/// `searchpath_t` from quakefs.c.
#[repr(C)]
pub struct SearchPathC {
    pub path_id: c_uint,
    pub filename: [c_char; MAX_OSPATH],
    pub pack: *mut PackC,
    pub zip: *mut ZipPackC,
    pub next: *mut SearchPathC,
}

// The paкdata/contentmark tables are internal to the C file -- `static`, never
// passed across the ABI -- so they are modelled with borrowed C strings rather
// than raw pointers, which keeps them immutable and shareable.  Their contents
// are copied from quakefs.c and the gate compares them entry for entry.

/// `pakdata_t` from quakefs.c.
struct PakDataC {
    numfiles: c_int,
    crc: c_uint,
    size: c_long,
    dirname: &'static CStr,
}

/// `contentmark_t` from quakefs.c.
struct ContentMarkC {
    name: &'static CStr,
    filelen: c_int,
}

/// The anonymous `contentdata[]` element from quakefs.c.
struct ContentDataC {
    marks: &'static [ContentMarkC],
    dirname: &'static CStr,
    gameflag: c_uint,
    /// Flags this match takes back from the same archive.
    supersedes: c_uint,
    /// Members in Raven's pak, which a faithful repack keeps.
    numfiles: c_int,
}

/// `fshandle_t` from quakefs.h.
#[repr(C)]
pub struct FSHandleC {
    pub file: *mut CFile,
    pub pak: c_int,
    pub start: c_long,
    pub length: c_long,
    pub pos: c_long,
    pub data: *mut u8,
}

/// `FILE` is opaque to the port: it is only ever passed to libc.
pub type CFile = c_void;

const PTR_SIZE: usize = core::mem::size_of::<*mut c_void>();
const PTR_ALIGN: usize = core::mem::align_of::<*mut c_void>();
const LONG_SIZE: usize = core::mem::size_of::<c_long>();
const LONG_ALIGN: usize = core::mem::align_of::<c_long>();

const fn align_up(x: usize, align: usize) -> usize {
    (x + align - 1) & !(align - 1)
}

// Pointer-width-derived, because the same archive is built for wasm32 where a
// pointer and a long are four bytes; the ABI gate runs the same checks under
// node for exactly that reason.
const _: () = {
    assert!(core::mem::offset_of!(PackFileC, filepos) == PAK_PATH_LENGTH);
    assert!(core::mem::size_of::<PackFileC>() == PAK_PATH_LENGTH + 8);

    assert!(core::mem::offset_of!(PackHeaderC, dirofs) == 4);
    assert!(core::mem::size_of::<PackHeaderC>() == 12);

    assert!(core::mem::offset_of!(PakFilesC, filepos) == MAX_QPATH);
    assert!(core::mem::size_of::<PakFilesC>() == MAX_QPATH + 8);

    // MAX_OSPATH is mingw-w64's 260 on Windows, which is not a multiple of a
    // pointer, so the handle after the name is padded up to one.
    assert!(core::mem::offset_of!(PackC, filename) == 0);
    assert!(core::mem::offset_of!(PackC, handle) == align_up(MAX_OSPATH, PTR_ALIGN));
    assert!(core::mem::offset_of!(PackC, numfiles)
        == align_up(MAX_OSPATH, PTR_ALIGN) + PTR_SIZE);
    // numfiles is an int and files is a pointer, so the padding between them
    // is the pointer's alignment, not a constant: 4 bytes of padding on LP64,
    // none on ILP32.  The wasm arm of check-rust-abi.sh is what caught the
    // hardcoded 8 here -- the layout has to be derived for any pointer width.
    assert!(core::mem::offset_of!(PackC, files)
        == align_up(align_up(MAX_OSPATH, PTR_ALIGN) + PTR_SIZE + 4, PTR_ALIGN));

    assert!(core::mem::offset_of!(ZipFilesC, index) == MAX_QPATH);
    assert!(core::mem::offset_of!(ZipFilesC, filelen) == MAX_QPATH + 4);
    assert!(core::mem::offset_of!(ZipFilesC, filepos) == MAX_QPATH + 8);

    assert!(core::mem::offset_of!(SearchPathC, path_id) == 0);
    assert!(core::mem::offset_of!(SearchPathC, filename) == 4);

    // fshandle_t mixes a pointer, an int and three longs, so its offsets are
    // the C compiler's padding rules and not a formula worth restating by
    // hand: derive them from the widths, exactly as the other ports do for
    // the structs whose shape depends on the target.
    assert!(core::mem::offset_of!(FSHandleC, file) == 0);
    assert!(core::mem::offset_of!(FSHandleC, pak) == PTR_SIZE);
    assert!(core::mem::offset_of!(FSHandleC, start) == align_up(PTR_SIZE + 4, LONG_ALIGN));
    assert!(core::mem::offset_of!(FSHandleC, length)
        == align_up(PTR_SIZE + 4, LONG_ALIGN) + LONG_SIZE);
    assert!(core::mem::offset_of!(FSHandleC, pos)
        == align_up(PTR_SIZE + 4, LONG_ALIGN) + 2 * LONG_SIZE);
    assert!(core::mem::offset_of!(FSHandleC, data)
        == align_up(align_up(PTR_SIZE + 4, LONG_ALIGN) + 3 * LONG_SIZE, PTR_ALIGN));
    assert!(core::mem::size_of::<FSHandleC>()
        == align_up(align_up(align_up(PTR_SIZE + 4, LONG_ALIGN) + 3 * LONG_SIZE, PTR_ALIGN) + PTR_SIZE, PTR_ALIGN));

    // HashIndexC and CacheUserC are the hashindex and zone ports' own layouts,
    // checked against the real C structs by their gates and by
    // scripts/check-rust-abi.sh; this module embeds them by value and does not
    // restate their sizes, which is the whole point of importing them.
};

//============================================================================
// the tables, copied from quakefs.c
//============================================================================

/// `pakdata[]` -- Raven's shipped paks, by file count, directory CRC and size.
static PAKDATA: [PakDataC; MAX_PAKDATA] = [
    PakDataC { numfiles: 696, crc: 34289, size: 22704056, dirname: c"data1" },
    PakDataC { numfiles: 523, crc: 2995, size: 75601170, dirname: c"data1" },
    PakDataC { numfiles: 183, crc: 4807, size: 17742721, dirname: c"data1" },
    PakDataC { numfiles: 245, crc: 1478, size: 49089114, dirname: c"portals" },
    PakDataC { numfiles: 102, crc: 41062, size: 10780245, dirname: c"hw" },
];

/// `demo_pakdata[]` -- the Nov 1997 demo's single pak.
static DEMO_PAKDATA: [PakDataC; 1] = [
    PakDataC { numfiles: 797, crc: 22780, size: 27750257, dirname: c"data1" },
];

/// `oem0_pakdata[]` -- the Matrox m3D bundle's Continent of Blackmarsh pak.
static OEM0_PAKDATA: [PakDataC; 1] = [
    PakDataC { numfiles: 697, crc: 9787, size: 22720659, dirname: c"data1" },
];

/// `old_pakdata[]` -- the pre-1.11 CDs, demos and OEM bundles.
static OLD_PAKDATA: [PakDataC; 7] = [
    PakDataC { numfiles: 697, crc: 53062, size: 21714275, dirname: c"data1" },
    PakDataC { numfiles: 525, crc: 47762, size: 76958474, dirname: c"data1" },
    PakDataC { numfiles: 701, crc: 20870, size: 23537707, dirname: c"data1" },
    PakDataC { numfiles: -1, crc: 0, size: 22719295, dirname: c"data1" },
    PakDataC { numfiles: -1, crc: 0, size: 17739969, dirname: c"data1" },
    PakDataC { numfiles: 98, crc: 25864, size: 10678369, dirname: c"hw" },
    PakDataC { numfiles: 40, crc: 48258, size: 3357888, dirname: c"hw" },
];

/// `mark_data1_pak0[]` -- the v1.11 registered pak0's fingerprint.
static MARK_DATA1_PAK0: [ContentMarkC; 6] = [
    ContentMarkC { name: c"maplist.txt", filelen: 193 },
    ContentMarkC { name: c"puzzles.txt", filelen: 1131 },
    ContentMarkC { name: c"default.cfg", filelen: 2793 },
    ContentMarkC { name: c"gfx.wad", filelen: 10732 },
    ContentMarkC { name: c"gfx/palette.lmp", filelen: 768 },
    ContentMarkC { name: c"maps/demo1.bsp", filelen: 1896452 },
];

/// `mark_data1_pak1[]` -- the v1.11 registered pak1's fingerprint.
static MARK_DATA1_PAK1: [ContentMarkC; 4] = [
    ContentMarkC { name: c"gfx/pop.lmp", filelen: 256 },
    ContentMarkC { name: c"maps/eidolon.bsp", filelen: 528796 },
    ContentMarkC { name: c"maps/cath.bsp", filelen: 2013328 },
    ContentMarkC { name: c"maps/egypt1.bsp", filelen: 2338472 },
];

/// `mark_portals[]` -- the Portal of Praevus fingerprint.
static MARK_PORTALS: [ContentMarkC; 4] = [
    ContentMarkC { name: c"default.cfg", filelen: 3164 },
    ContentMarkC { name: c"maps/keep1.bsp", filelen: 2500124 },
    ContentMarkC { name: c"maps/tibet1.bsp", filelen: 2463304 },
    ContentMarkC { name: c"maps/tibet7.bsp", filelen: 2749412 },
];

/// `mark_data1_demo[]` -- the Nov. 1997 demo pak0's fingerprint (#130).  A
/// superset of the v1.11 pak0, so its row supersedes GAME_REGISTERED0.
static MARK_DATA1_DEMO: [ContentMarkC; 5] = [
    ContentMarkC { name: c"strings.txt", filelen: 16539 },
    ContentMarkC { name: c"models/h_cru.mdl", filelen: 16896 },
    ContentMarkC { name: c"models/h_nec.mdl", filelen: 8052 },
    ContentMarkC { name: c"models/castrch.mdl", filelen: 16996 },
    ContentMarkC { name: c"gfx/menu/netp2.lmp", filelen: 7760 },
];

/// `mark_data1_old_demo[]` -- the Aug. 1997 (0.42) demo pak0's fingerprint
/// (#130).  Read off a pak whose MD5 is the one `OLD_PAKDATA[2]` records
/// (208643a09193dafbca4b851762479438): 701 files, 23,537,707 bytes.  Two
/// members match the v1.11 pak0 marks, so it does not match that row as a
/// whole and supersedes nothing; and none of the Nov. 1997 demo's marks
/// matches here, so a Nov-demo pk3 can never gain `GAME_OLD_DEMO` from
/// this row.
static MARK_DATA1_OLD_DEMO: [ContentMarkC; 5] = [
    ContentMarkC { name: c"default.cfg", filelen: 2646 },
    ContentMarkC { name: c"strings.txt", filelen: 12300 },
    ContentMarkC { name: c"gfx.wad", filelen: 112732 },
    ContentMarkC { name: c"maps/demo1.bsp", filelen: 2440396 },
    ContentMarkC { name: c"models/h_ogre.mdl", filelen: 14900 },
];

/// `mark_hw_pak4[]` -- HexenWorld 0.11 and 0.14 - 0.15 share all 98 of
/// 0.11's names and sizes, hence two whole-pak counts for one fingerprint (#130).
static MARK_HW_PAK4: [ContentMarkC; 5] = [
    ContentMarkC { name: c"maps/hwdm1.bsp", filelen: 1066196 },
    ContentMarkC { name: c"maps/hwdm3.bsp", filelen: 620284 },
    ContentMarkC { name: c"maps/hwdm5.bsp", filelen: 1521668 },
    ContentMarkC { name: c"sound/taunt/taunt001.wav", filelen: 9996 },
    ContentMarkC { name: c"models/h_suc.mdl", filelen: 6268 },
];

/// `contentdata[]` -- which marks identify which edition, and where Raven
/// shipped it.
static CONTENTDATA: [ContentDataC; MAX_CONTENTDATA] = [
    ContentDataC {
        marks: &MARK_DATA1_PAK0,
        dirname: c"data1",
        gameflag: GAME_REGISTERED0,
        supersedes: 0,
        numfiles: 696,
    },
    ContentDataC {
        marks: &MARK_DATA1_PAK1,
        dirname: c"data1",
        gameflag: GAME_REGISTERED1,
        supersedes: 0,
        numfiles: 523,
    },
    ContentDataC {
        marks: &MARK_DATA1_DEMO,
        dirname: c"data1",
        gameflag: GAME_DEMO,
        supersedes: GAME_REGISTERED0,
        numfiles: 797,
    },
    ContentDataC {
        marks: &MARK_DATA1_OLD_DEMO,
        dirname: c"data1",
        gameflag: GAME_OLD_DEMO,
        supersedes: 0,
        numfiles: 701,
    },
    ContentDataC {
        marks: &MARK_PORTALS,
        dirname: c"portals",
        gameflag: GAME_PORTALS,
        supersedes: 0,
        numfiles: 245,
    },
    ContentDataC {
        marks: &MARK_HW_PAK4,
        dirname: c"hw",
        gameflag: GAME_HEXENWORLD,
        supersedes: 0,
        numfiles: 98,
    },
    ContentDataC {
        marks: &MARK_HW_PAK4,
        dirname: c"hw",
        gameflag: GAME_HEXENWORLD,
        supersedes: 0,
        numfiles: 102,
    },
];

/// `pop[]` -- the graphic that has to be in the pak for registered features.
/// Used only by the CRC walk in check_known_paks.
static POP: [u16; 128] = [
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x6600, 0x0000, 0x0000, 0x0000, 0x6600, 0x0000,
    0x0000, 0x0066, 0x0000, 0x0000, 0x0000, 0x0000, 0x0067, 0x0000,
    0x0000, 0x6665, 0x0000, 0x0000, 0x0000, 0x0000, 0x0065, 0x6600,
    0x0063, 0x6561, 0x0000, 0x0000, 0x0000, 0x0000, 0x0061, 0x6563,
    0x0064, 0x6561, 0x0000, 0x0000, 0x0000, 0x0000, 0x0061, 0x6564,
    0x0064, 0x6564, 0x0000, 0x6469, 0x6969, 0x6400, 0x0064, 0x6564,
    0x0063, 0x6568, 0x6200, 0x0064, 0x6864, 0x0000, 0x6268, 0x6563,
    0x0000, 0x6567, 0x6963, 0x0064, 0x6764, 0x0063, 0x6967, 0x6500,
    0x0000, 0x6266, 0x6769, 0x6a68, 0x6768, 0x6a69, 0x6766, 0x6200,
    0x0000, 0x0062, 0x6566, 0x6666, 0x6666, 0x6666, 0x6562, 0x0000,
    0x0000, 0x0000, 0x0062, 0x6364, 0x6664, 0x6362, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0062, 0x6662, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0061, 0x6661, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x6500, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x6400, 0x0000, 0x0000, 0x0000,
];

//============================================================================
// the ported state
//============================================================================

/// `static searchpath_t *fs_searchpaths` -- every directory and archive on the
/// path, most recently added first.
static mut FS_SEARCHPATHS: *mut SearchPathC = core::ptr::null_mut();
/// `static searchpath_t *fs_base_searchpaths` -- the base without gamedirs.
static mut FS_BASE_SEARCHPATHS: *mut SearchPathC = core::ptr::null_mut();
/// `static searchpath_t *fs_base_nomp_searchpaths` -- the base before the
/// mission pack was folded in.  Host_Game_f unwinds to this one; see the long
/// comment at the unwind site (uhexen2-5vb6).
static mut FS_BASE_NOMP_SEARCHPATHS: *mut SearchPathC = core::ptr::null_mut();
/// `static zippack_t *fs_lastzip`, `static const zipfiles_t *fs_lastzipentry`
/// -- state left by the most recent FS_OpenFile_Internal, set only when the
/// lookup landed on a DEFLATED entry.
static mut FS_LASTZIP: *mut ZipPackC = core::ptr::null_mut();
static mut FS_LASTZIPENTRY: *const ZipFilesC = core::ptr::null();
/// `static const char *fs_basedir`.
static mut FS_BASEDIR: *const c_char = core::ptr::null();
/// `static char fs_gamedir[MAX_OSPATH]` and `static char fs_userdir[...]`.
static mut FS_GAMEDIR: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
static mut FS_USERDIR: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
/// `static unsigned int fs_portals_path_id`.
static mut FS_PORTALS_PATH_ID: c_uint = 0;
/// `static byte *loadbuf`, `static cache_user_t *loadcache`, `static long
/// loadsize`, `static int zone_num` -- the LOADFILE_STACK and LOADFILE_CACHE
/// state, set by FS_LoadFile's callers.
static mut LOADBUF: *mut u8 = core::ptr::null_mut();
static mut LOADCACHE: *mut CacheUserC = core::ptr::null_mut();
static mut LOADSIZE: c_long = 0;
static mut ZONE_NUM: c_int = 0;
/// `static int listname_count`, `static char *listnames[MAX_LISTNAMES]`.
static mut LISTNAME_COUNT: c_int = 0;
static mut LISTNAMES: [*mut c_char; MAX_LISTNAMES] = [core::ptr::null_mut(); MAX_LISTNAMES];
/// `static char fs_lastfile_source[MAX_OSPATH]`.
static mut FS_LASTFILE_SOURCE: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
/// `static searchpath_t *fs_hw_saved_paths` and the gamedir it restores.
static mut FS_HW_SAVED_PATHS: *mut SearchPathC = core::ptr::null_mut();
static mut FS_HW_SAVED_GAME: [c_char; MAX_QPATH] = [0; MAX_QPATH];
static mut FS_HW_SAVED_GAMEDIR: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
static mut FS_HW_SAVED_USERDIR: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
static mut FS_HW_SAVED_FLAGS: c_uint = 0;

/*----------------------------------------------------------------------------
 * the exported globals
 *
 * On every target but wasm32 the port owns the storage; there rustc emits
 * #[no_mangle] statics as local symbols and the C in
 * engine/rust/wasm_globals.c owns it, with these declarations pointing at it.
 * Same names, types and initial values either way.
 *--------------------------------------------------------------------------*/

/// `char fs_gamedir_nopath[MAX_QPATH]` -- the current gamedir's name.
#[cfg(not(target_family = "wasm"))]
#[no_mangle]
pub static mut fs_gamedir_nopath: [c_char; MAX_QPATH] = [0; MAX_QPATH];
#[cfg(target_family = "wasm")]
extern "C" {
    pub static mut fs_gamedir_nopath: [c_char; MAX_QPATH];
}

/// `unsigned int gameflags` -- which editions' data was found at startup.
#[cfg(not(target_family = "wasm"))]
#[no_mangle]
pub static mut gameflags: c_uint = 0;
#[cfg(target_family = "wasm")]
extern "C" {
    pub static mut gameflags: c_uint;
}

/// `long fs_filesize` -- the size of the last file opened through the FS API.
#[cfg(not(target_family = "wasm"))]
#[no_mangle]
pub static mut fs_filesize: c_long = 0;
#[cfg(target_family = "wasm")]
extern "C" {
    pub static mut fs_filesize: c_long;
}

/// `int file_from_pak` -- whether the last file opened came from a pak.
#[cfg(not(target_family = "wasm"))]
#[no_mangle]
pub static mut file_from_pak: c_int = 0;
#[cfg(target_family = "wasm")]
extern "C" {
    pub static mut file_from_pak: c_int;
}

/// `cvar_t oem = {"oem", "0", CVAR_ROM}` -- registered by FS_Init.
#[cfg(not(target_family = "wasm"))]
#[no_mangle]
pub static mut oem: CvarC = CvarC {
    name: c"oem".as_ptr(),
    string: c"0".as_ptr() as *mut c_char,
    flags: CVAR_ROM,
    value: 0.0,
    integer: 0,
    callback: None,
    next: core::ptr::null_mut(),
    default_string: core::ptr::null_mut(),
};
#[cfg(target_family = "wasm")]
extern "C" {
    pub static mut oem: CvarC;
}

/// `cvar_t registered = {"registered", "0", CVAR_ROM}` -- registered by
/// FS_Init.
#[cfg(not(target_family = "wasm"))]
#[no_mangle]
pub static mut registered: CvarC = CvarC {
    name: c"registered".as_ptr(),
    string: c"0".as_ptr() as *mut c_char,
    flags: CVAR_ROM,
    value: 0.0,
    integer: 0,
    callback: None,
    next: core::ptr::null_mut(),
    default_string: core::ptr::null_mut(),
};
#[cfg(target_family = "wasm")]
extern "C" {
    pub static mut registered: CvarC;
}

//============================================================================
// the four hashindex inlines, reproduced
//============================================================================
// `Hash_First`, `Hash_Next`, `Hash_GenerateKeyString` and `Hash_GenerateKeyInt`
// are `static inline` in engine/h2shared/hashindex.h (:47, :59, :70, :90): they
// have no symbol, so no FFI can reach them and every C caller compiles its own
// copy.  quakefs.c calls the first three nine times (445-449, 604-607, 820-823,
// 1550-1580), so the faithful translation is another copy here rather than an
// export from the hashindex port -- which is what that port's own header note
// says, and why it does not export them either.
//
// The bodies are the header's, including the one detail that matters for
// parity: `*string` is a C `char`, so a byte at or above 0x80 arrives
// sign-extended, `q_tolower` leaves it negative, and the hash accumulator goes
// negative with it.  Reading the byte as `c_char` and widening reproduces that.

/// `q_isupper` from common/q_ctype.h:32 -- ASCII A-Z only.
#[inline]
fn q_isupper(c: c_int) -> bool {
    c >= b'A' as c_int && c <= b'Z' as c_int
}

/// `q_tolower` from common/q_ctype.h:89 -- `c | ('a' - 'A')` when upper, and
/// the byte unchanged (including negative) otherwise.
#[inline]
fn q_tolower(c: c_int) -> c_int {
    if q_isupper(c) {
        c | (b'a' as c_int - b'A' as c_int)
    } else {
        c
    }
}

/// `Hash_First` -- the first index in a hash entry's chain, or -1 if empty.
#[inline]
unsafe fn hash_first(hi: *mut HashIndexC, key: c_int) -> c_int {
    *(*hi).hash.add((key & (*hi).hash_mask) as usize)
}

/// `Hash_Next` -- the next index in the chain, or -1 at the end of it.
#[inline]
unsafe fn hash_next(hi: *mut HashIndexC, index: c_int) -> c_int {
    *(*hi).index_chain.add(index as usize)
}

/// `Hash_GenerateKeyString` -- the string hash, case-folded when the caller
/// says so.  Every quakefs.c call passes `false`.
#[inline]
unsafe fn hash_generate_key_string(
    hi: *mut HashIndexC,
    string: *const c_char,
    case_sensitive: c_int,
) -> c_int {
    let mut hash: c_int = 0;
    let mut p = string;
    let mut i: c_int = 0;

    if case_sensitive != 0 {
        while *p != 0 {
            hash += (*p as c_int) * (i + 119);
            p = p.add(1);
            i += 1;
        }
    } else {
        while *p != 0 {
            hash += q_tolower(*p as c_int) * (i + 119);
            p = p.add(1);
            i += 1;
        }
    }

    hash & (*hi).hash_mask
}

/// `Hash_GenerateKeyInt`.  quakefs.c has no call site for this one -- the C
/// callers that do are elsewhere -- but the header's inline is reproduced with
/// the other three so the set stays together.
#[inline]
#[allow(dead_code)]
unsafe fn hash_generate_key_int(hi: *mut HashIndexC, n: c_int) -> c_int {
    n & (*hi).hash_mask
}

//============================================================================
// miniz, which stays C
//============================================================================
// `zippack_t` embeds `mz_zip_archive` *by value*, so this struct is
// reproduced in full rather than standing in as an opaque pointer: C fills and
// reads it through the pointer, and a shorter type would move `numfiles`,
// `files` and `hash` in `ZipPackC`.  Only three of its fields are ever touched
// here -- m_pRead, m_pIO_opaque and m_total_files -- but the ones between them
// are what put those at the right offsets, and
// engine/rust/tests/abi_layout.c checks the lot against the real header on the
// host and again under emcc for ILP32.

/// `mz_file_read_func` from miniz.h.
pub type MzFileReadFunc =
    Option<unsafe extern "C" fn(opaque: *mut c_void, ofs: u64, buf: *mut c_void, n: usize) -> usize>;

/// `MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE` and
/// `MZ_ZIP_MAX_ARCHIVE_FILE_COMMENT_SIZE` from miniz.h:488.
const MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE: usize = 512;
const MZ_ZIP_MAX_ARCHIVE_FILE_COMMENT_SIZE: usize = 512;

/// `mz_zip_archive` from miniz.h:618-645.  Field names are miniz's, kept
/// verbatim so a reader can diff this against the header.
#[repr(C)]
#[allow(non_snake_case)]
pub struct MzZipArchive {
    pub m_archive_size: u64,
    pub m_central_directory_file_ofs: u64,
    pub m_total_files: u32,
    pub m_zip_mode: c_int,
    pub m_zip_type: c_int,
    pub m_last_error: c_int,
    pub m_file_offset_alignment: u64,
    pub m_pAlloc: *mut c_void,
    pub m_pFree: *mut c_void,
    pub m_pRealloc: *mut c_void,
    pub m_pAlloc_opaque: *mut c_void,
    pub m_pRead: MzFileReadFunc,
    pub m_pWrite: *mut c_void,
    pub m_pNeeds_keepalive: *mut c_void,
    pub m_pIO_opaque: *mut c_void,
    pub m_pState: *mut c_void,
}

/// `mz_zip_archive_file_stat` from miniz.h:505-543.  Filled wholesale by
/// `mz_zip_reader_file_stat`, so every field has to be here, not only the five
/// the loader reads.
#[repr(C)]
pub struct MzZipArchiveFileStat {
    pub m_file_index: u32,
    pub m_central_dir_ofs: u64,
    pub m_version_made_by: u16,
    pub m_version_needed: u16,
    pub m_bit_flag: u16,
    pub m_method: u16,
    pub m_crc32: u32,
    pub m_comp_size: u64,
    pub m_uncomp_size: u64,
    pub m_internal_attr: u16,
    pub m_external_attr: u32,
    pub m_local_header_ofs: u64,
    pub m_comment_size: u32,
    pub m_is_directory: c_int,
    pub m_is_encrypted: c_int,
    pub m_is_supported: c_int,
    pub m_filename: [c_char; MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE],
    pub m_comment: [c_char; MZ_ZIP_MAX_ARCHIVE_FILE_COMMENT_SIZE],
}

// The offsets below are the ones the C compiler reported for the host; the
// wasm32 build re-derives them from the widths, exactly as the other ports do,
// and abi_layout.c compares both.
const _: () = {
    assert!(core::mem::offset_of!(MzZipArchive, m_total_files) == 16);
    // 16 (two u64s) + three enums + padding to 8 gives the alignment field at
    // 32, and the ten pointers follow it; the whole struct rounds up to 8.
    assert!(core::mem::offset_of!(MzZipArchive, m_pRead) == 40 + 4 * PTR_SIZE);
    assert!(core::mem::offset_of!(MzZipArchive, m_pIO_opaque) == 40 + 7 * PTR_SIZE);
    assert!(core::mem::size_of::<MzZipArchive>() == align_up(40 + 9 * PTR_SIZE, 8));

    assert!(core::mem::offset_of!(MzZipArchiveFileStat, m_method) == 16 + 6);
    assert!(core::mem::offset_of!(MzZipArchiveFileStat, m_uncomp_size) == 40);
    assert!(core::mem::offset_of!(MzZipArchiveFileStat, m_is_directory) == 64 + 4);
    assert!(core::mem::offset_of!(MzZipArchiveFileStat, m_is_supported) == 64 + 4 + 8);
    assert!(core::mem::offset_of!(MzZipArchiveFileStat, m_filename) == 80);
    assert!(core::mem::size_of::<MzZipArchiveFileStat>()
        == 80 + MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE + MZ_ZIP_MAX_ARCHIVE_FILE_COMMENT_SIZE);
};

extern "C" {
    fn mz_zip_reader_init(zip: *mut MzZipArchive, size: u64, flags: c_uint) -> c_int;
    fn mz_zip_reader_end(zip: *mut MzZipArchive) -> c_int;
    fn mz_zip_reader_file_stat(
        zip: *mut MzZipArchive,
        index: c_uint,
        stat: *mut MzZipArchiveFileStat,
    ) -> c_int;
    fn mz_zip_reader_extract_to_mem(
        zip: *mut MzZipArchive,
        index: c_uint,
        buf: *mut c_void,
        size: usize,
        flags: c_uint,
    ) -> c_int;
}

//============================================================================
// libc and the engine surface the loader group calls
//============================================================================

/// `FILE` is opaque to the port; it is only ever passed to libc.
pub type LibcFile = c_void;

/// `SEEK_SET` from stdio.h.
const SEEK_SET: c_int = 0;
/// `SEEK_END` from stdio.h.
const SEEK_END: c_int = 2;

#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}

extern "C" {
    // On Windows, sys_fopen.c's Sys_fopen: UTF-8 path to _wfopen (#647).  The
    // differential harness runs on Linux and links no sys_fopen.c.
    #[cfg_attr(windows, link_name = "Sys_fopen")]
    fn fopen(path: *const c_char, mode: *const c_char) -> *mut LibcFile;
    fn fclose(f: *mut LibcFile) -> c_int;
    fn fread(ptr: *mut c_void, size: usize, n: usize, f: *mut LibcFile) -> usize;
    fn fseek(f: *mut LibcFile, off: c_long, whence: c_int) -> c_int;
    fn ftell(f: *mut LibcFile) -> c_long;
    fn malloc(size: usize) -> *mut c_void;
    fn free(ptr: *mut c_void);
    fn memset(dst: *mut c_void, c: c_int, n: usize) -> *mut c_void;
    fn memcpy(dst: *mut c_void, src: *const c_void, n: usize) -> *mut c_void;
    fn strlen(s: *const c_char) -> usize;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;

    /// printsys.h: `Sys_Printf(fmt, ...)` is `CON_Printf(_PRINT_TERMONLY, ...)`.
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    /// common.h, FUNC_NORETURN: the fatal paths never return.
    fn Sys_Error(fmt: *const c_char, ...) -> !;

    fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
    /// common.h:61 -- `q_strlcpy` plus a `Sys_Error` naming the caller and its
    /// line when the source does not fit.  The port passes the C file's own
    /// line numbers so the diagnostic text matches byte for byte.
    fn qerr_strlcpy(
        caller: *const c_char,
        linenum: c_int,
        dst: *mut c_char,
        src: *const c_char,
        size: usize,
    ) -> usize;
}

/// `_PRINT_TERMONLY` from engine/h2shared/printsys.h.
const PRINT_TERMONLY: c_uint = 1;
/// `Con_Infof(SYS, ...)`: safe, non-notifying, included in the system report.
const PRINT_SYS: c_uint = 4 | 8 | (1 << 8);

/// `LittleLong` from common/q_endian.h -- the identity on a little-endian
/// host, `LongSwap` on a big-endian one, so it is a property of the bytes read
/// rather than of the field holding them, exactly as wad.rs records.
#[inline]
fn little_long(v: c_int) -> c_int {
    #[cfg(target_endian = "little")]
    {
        v
    }
    #[cfg(target_endian = "big")]
    {
        v.swap_bytes()
    }
}

//============================================================================
// the path builders
//============================================================================

/// `FS_NUM_BUFFS` and `FS_BUFFERLEN` from quakefs.c:3533-3534.
const FS_NUM_BUFFS: usize = 4;
const FS_BUFFERLEN: usize = 1024;

/// `_PRINT_DEVEL` from engine/h2shared/printsys.h -- what the C's
/// `Con_DPrintf` macro passes as CON_Printf's first argument.
const PRINT_DEVEL: c_uint = 2;

/// `get_fs_buffer` -- four rotating 1024-byte buffers, so a caller may hold
/// two paths at once (the C comment on FS_MakePath's callers relies on it).
static mut FS_BUFFERS: [[c_char; FS_BUFFERLEN]; FS_NUM_BUFFS] = [[0; FS_BUFFERLEN]; FS_NUM_BUFFS];
static mut FS_BUFFER_IDX: c_int = 0;

unsafe fn get_fs_buffer() -> *mut c_char {
    FS_BUFFER_IDX = (FS_BUFFER_IDX + 1) & (FS_NUM_BUFFS as c_int - 1);
    // Raw arithmetic rather than indexing: indexing a `static mut` array forms
    // a reference, which the crate avoids everywhere else for the same reason.
    (&raw mut FS_BUFFERS)
        .cast::<c_char>()
        .add(FS_BUFFER_IDX as usize * FS_BUFFERLEN)
}

/// `IS_DIR_SEPARATOR` from common/filenames.h -- '\\' counts only on Windows.
#[inline]
fn is_dir_separator(c: c_char) -> bool {
    #[cfg(windows)]
    {
        c == b'/' as c_char || c == b'\\' as c_char
    }
    #[cfg(not(windows))]
    {
        c == b'/' as c_char
    }
}

/// `DIR_SEPARATOR_CHAR` from common/filenames.h.
#[inline]
const fn dir_separator_char() -> c_char {
    #[cfg(windows)]
    {
        b'\\' as c_char
    }
    #[cfg(not(windows))]
    {
        b'/' as c_char
    }
}

/// `init_MakePath` -- write the base directory into `buf`, append a separator
/// if it does not end in one, and report how many bytes that took.  Returns -1
/// when the base does not fit, which is what turns into `*error = 1`.
unsafe fn init_MakePath(base: c_int, buf: *mut c_char, siz: usize) -> c_int {
    let mut len: c_int = match base {
        MAKEPATH_USERDIR => q_strlcpy(buf, (&raw const FS_USERDIR).cast::<c_char>(), siz) as c_int,
        MAKEPATH_GAMEDIR => q_strlcpy(buf, (&raw const FS_GAMEDIR).cast::<c_char>(), siz) as c_int,
        MAKEPATH_USERBASE => q_strlcpy(
            buf,
            (*host_parms).userdir,
            siz,
        ) as c_int,
        MAKEPATH_BASEDIR => q_strlcpy(buf, fs_basedir_ptr(), siz) as c_int,
        _ => {
            Sys_Error(c"%s: Bad FS_BASE".as_ptr(), c"init_MakePath".as_ptr());
        }
    };

    if len >= siz as c_int - 1 {
        return -1;
    }
    if len != 0 && !is_dir_separator(*buf.add(len as usize)) {
        *buf.add(len as usize) = dir_separator_char();
        len += 1;
    }
    *buf.add(len as usize) = 0;
    len
}

/// `do_MakePath` -- the base, then the path, then the truncation flag.
unsafe fn do_MakePath(
    base: c_int,
    error: *mut c_int,
    buf: *mut c_char,
    siz: usize,
    path: *const c_char,
) -> *mut c_char {
    let mut len = init_MakePath(base, buf, siz);

    if len < 0 {
        if !error.is_null() {
            *error = 1;
        }
        CON_Printf(
            PRINT_DEVEL,
            c"%s: overflow (string truncated)\n".as_ptr(),
            c"do_MakePath".as_ptr(),
        );
        return buf;
    }

    len = q_strlcat(buf, path, siz) as c_int;
    if len < siz as c_int {
        if !error.is_null() {
            *error = 0;
        }
    } else {
        if !error.is_null() {
            *error = 1;
        }
        CON_Printf(
            PRINT_DEVEL,
            c"%s: overflow (string truncated)\n".as_ptr(),
            c"do_MakePath".as_ptr(),
        );
    }

    buf
}

/// `FS_MakePath` -- into the next of the four rotating buffers.
#[no_mangle]
pub unsafe extern "C" fn FS_MakePath(
    base: c_int,
    error: *mut c_int,
    path: *const c_char,
) -> *mut c_char {
    do_MakePath(base, error, get_fs_buffer(), FS_BUFFERLEN, path)
}

/// `FS_MakePath_BUF` -- into the caller's buffer.
#[no_mangle]
pub unsafe extern "C" fn FS_MakePath_BUF(
    base: c_int,
    error: *mut c_int,
    buf: *mut c_char,
    siz: usize,
    path: *const c_char,
) -> *mut c_char {
    do_MakePath(base, error, buf, siz, path)
}

/// `FSERR_MakePath_BUF` -- `do_MakePath` but fatal on overflow, with the C's
/// caller/line in the message.
unsafe fn fserr_make_path_buf(
    caller: *const c_char,
    linenum: c_int,
    base: c_int,
    buf: *mut c_char,
    siz: usize,
    path: *const c_char,
) -> *mut c_char {
    let mut err: c_int = 0;
    let p = do_MakePath(base, &mut err, buf, siz, path);

    if err != 0 {
        Sys_Error(
            c"%s: %d: string buffer overflow!".as_ptr(),
            caller,
            linenum,
        );
    }
    p
}

#[cfg(feature = "strlcat")]
use crate::strlcat::q_strlcat;
#[cfg(not(feature = "strlcat"))]
extern "C" {
    fn q_strlcat(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}

extern "C" {
    /// engine/hexen2/host.h -- set by Sys_Init before anything builds a path.
    static host_parms: *mut crate::zone::QuakeParmsC;
}

/// The path builders read the C's own `static const char *fs_basedir` through
/// this, so there is one place that knows how it is spelled.
#[inline]
unsafe fn fs_basedir_ptr() -> *const c_char {
    FS_BASEDIR
}

/*----------------------------------------------------------------------------
 * the three helpers engine/rust/quakefs_variadic.c calls
 *
 * That file is C because a C-variadic signature cannot be *defined* in stable
 * Rust; it is not a second implementation of anything, and these are the only
 * names it needs -- the buffer it formats into, its length, and the base half
 * of do_MakePath.  The logic stays here.
 *--------------------------------------------------------------------------*/

/// The next of the four rotating buffers, for `FS_MakePath_VA`'s caller.
#[no_mangle]
pub unsafe extern "C" fn QuakeFS_GetBuffer() -> *mut c_char {
    get_fs_buffer()
}

/// `FS_BUFFERLEN` -- what that buffer can hold.
#[no_mangle]
pub extern "C" fn QuakeFS_BufferLen() -> usize {
    FS_BUFFERLEN
}

/// `init_MakePath` -- the base directory and its separator, which the shim
/// needs before it can format the rest of the path onto the end.
#[no_mangle]
pub unsafe extern "C" fn QuakeFS_MakePathPrefix(
    base: c_int,
    buf: *mut c_char,
    siz: usize,
) -> c_int {
    init_MakePath(base, buf, siz)
}

#[cfg(not(windows))]
extern "C" {
    /// engine/rust/quakefs_variadic.c, which owns it because reading
    /// `struct dirent` is an ABI concern rather than a porting one.
    pub fn FS_ResolveCasePath(
        basedir: *const c_char,
        relpath: *const c_char,
        resolved: *mut c_char,
    ) -> c_int;
    /// Drops FS_ResolveCasePath's directory-listing cache (same file).
    pub fn QuakeFS_CaseCacheFlush();
    /// Inside a lookup batch, whether the kept listings prove no entry of
    /// any case is at `relpath` under `basedir` (same file, #1225).
    pub fn FS_CaseKnownAbsent(basedir: *const c_char, relpath: *const c_char) -> c_int;
}

extern "C" {
    /// quakefs_variadic.c: restart an open lookup batch after a write or a
    /// searchpath change, so the batch does not answer from a listing, or a
    /// directory-exists answer, that the change made stale (#1225).
    pub fn FS_LookupBatchInvalidate();
}

//============================================================================
// the file syscall layer
//============================================================================
// `DO_USERDIRS` from engine/h2shared/h2config.h:57, disabled by sys.h:91 for
// Windows, OS/2 and Emscripten -- the web client gets one persistence root, so
// a separate userdir would put config.cfg and the savegames nowhere.  The
// cfg below is that same platform test, not merely a Windows one.
#[inline]
const fn do_userdirs() -> bool {
    !(cfg!(windows) || cfg!(target_family = "wasm"))
}

#[cfg(feature = "sys_win")]
use crate::sys_win::{Sys_FileType, Sys_filesize};
#[cfg(not(feature = "sys_win"))]
extern "C" {
    fn Sys_FileType(path: *const c_char) -> c_int;
    fn Sys_filesize(path: *const c_char) -> c_long;
}

extern "C" {
    fn q_snprintf(str: *mut c_char, size: usize, format: *const c_char, ...) -> c_int;

    /// engine/hexen2/host.h:55 -- the `developer` cvar, read as an address so
    /// nothing here assumes Rust exclusivity over a C-owned global.
    static mut developer: CvarC;
}

/// `FS_OpenFile_Internal` -- the one search loop every open, existence check
/// and handle open goes through.  `paks_only` skips the directory entries, so
/// a loose file that permanently hides the pak copy can be stepped over.
unsafe fn fs_open_file_internal(
    mut search: *mut SearchPathC,
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
    silent: c_int,
    paks_only: c_int,
) -> c_long {
    let mut ospath = [0 as c_char; MAX_OSPATH];

    file_from_pak = 0;
    FS_LASTZIP = core::ptr::null_mut();
    FS_LASTZIPENTRY = core::ptr::null();

    if paks_only == 0 && FS_QUAKE_MODE != FS_QUAKE_NONE {
        let found = fs_quake_music_open(filename, file, path_id);
        if found >= 0 {
            return found;
        }
    }

    // search through the path, one element at a time
    while !search.is_null() {
        if !(*search).pack.is_null() {
            // look through all the pak file elements
            let pak = (*search).pack;
            let key = hash_generate_key_string(&mut (*pak).hash, filename, 0);
            let mut i = hash_first(&mut (*pak).hash, key);
            while i != -1 {
                let entry = (*pak).files.add(i as usize);
                if q_strcasecmp((*entry).name.as_ptr(), filename) != 0 {
                    i = hash_next(&mut (*pak).hash, i);
                    continue;
                }
                // found it!
                fs_filesize = (*entry).filelen as c_long;
                file_from_pak = 1;
                q_strlcpy(
                    (&raw mut FS_LASTFILE_SOURCE).cast::<c_char>(),
                    (*pak).filename.as_ptr(),
                    MAX_OSPATH,
                );
                if !path_id.is_null() {
                    *path_id = (*search).path_id;
                }
                if file.is_null() {
                    // for FS_FileExists()
                    return fs_filesize;
                }
                // open a new file on the pakfile
                *file = fs_fopen((*pak).filename.as_ptr(), c"rb".as_ptr());
                if (*file).is_null() {
                    Sys_Error(c"Couldn't reopen %s".as_ptr(), (*pak).filename.as_ptr());
                }
                fseek(*file, (*entry).filepos as c_long, SEEK_SET);
                return fs_filesize;
            }
        } else if !(*search).zip.is_null() {
            // look through a mounted .pk3
            let zip = (*search).zip;
            let key = hash_generate_key_string(&mut (*zip).hash, filename, 0);
            let mut i = hash_first(&mut (*zip).hash, key);
            while i != -1 {
                let entry = (*zip).files.add(i as usize);
                if q_strcasecmp((*entry).name.as_ptr(), filename) != 0 {
                    i = hash_next(&mut (*zip).hash, i);
                    continue;
                }
                // found it!
                fs_filesize = (*entry).filelen as c_long;
                // An archive member is "from a pak" for every purpose that asks.
                file_from_pak = 1;
                q_strlcpy(
                    (&raw mut FS_LASTFILE_SOURCE).cast::<c_char>(),
                    (*zip).filename.as_ptr(),
                    MAX_OSPATH,
                );
                if !path_id.is_null() {
                    *path_id = (*search).path_id;
                }
                if file.is_null() {
                    // for FS_FileExists()
                    return fs_filesize;
                }

                if (*entry).filepos == -1 {
                    // STORED, offset not resolved yet
                    let mut st: MzZipArchiveFileStat = core::mem::zeroed();
                    let mut ofs: c_int = -2;

                    if mz_zip_reader_file_stat(&mut (*zip).archive, (*entry).index, &mut st) != 0 {
                        ofs = fs_zip_data_offset(zip, st.m_local_header_ofs);
                    }
                    // A local header we cannot parse demotes the entry to the
                    // inflate path rather than failing the lookup.
                    (*entry).filepos = if ofs < 0 { -2 } else { ofs };
                }

                if (*entry).filepos >= 0 {
                    // STORED: contiguous plain bytes, served like a pak member
                    *file = fs_fopen((*zip).filename.as_ptr(), c"rb".as_ptr());
                    if (*file).is_null() {
                        Sys_Error(c"Couldn't reopen %s".as_ptr(), (*zip).filename.as_ptr());
                    }
                    fseek(*file, (*entry).filepos as c_long, SEEK_SET);
                    return fs_filesize;
                }

                // DEFLATED: no FILE * can represent this.
                *file = core::ptr::null_mut();
                FS_LASTZIP = zip;
                FS_LASTZIPENTRY = entry;
                return fs_filesize;
            }
        } else if paks_only == 0 {
            // A load's misses are answered from the batch's listings, with no
            // stat per searchpath (#1225).
            #[cfg(not(windows))]
            if FS_CaseKnownAbsent((*search).filename.as_ptr(), filename) != 0 {
                search = (*search).next;
                continue;
            }
            // check a file in the directory tree
            q_snprintf(
                ospath.as_mut_ptr(),
                MAX_OSPATH,
                c"%s/%s".as_ptr(),
                (*search).filename.as_ptr(),
                filename,
            );
            fs_filesize = Sys_filesize(ospath.as_ptr());
            #[cfg(not(windows))]
            {
                if fs_filesize < 0 {
                    // case-insensitive fallback for loose files
                    if FS_ResolveCasePath(
                        (*search).filename.as_ptr(),
                        filename,
                        ospath.as_mut_ptr(),
                    ) != 0
                    {
                        fs_filesize = Sys_filesize(ospath.as_ptr());
                    }
                }
            }
            if fs_filesize < 0 {
                search = (*search).next;
                continue;
            }
            q_strlcpy(
                (&raw mut FS_LASTFILE_SOURCE).cast::<c_char>(),
                ospath.as_ptr(),
                MAX_OSPATH,
            );
            if !path_id.is_null() {
                *path_id = (*search).path_id;
            }
            if file.is_null() {
                // for FS_FileExists()
                return fs_filesize;
            }
            *file = fs_fopen(ospath.as_ptr(), c"rb".as_ptr());
            if (*file).is_null() {
                Sys_Error(c"Couldn't reopen %s".as_ptr(), ospath.as_ptr());
            }
            return fs_filesize;
        }

        search = (*search).next;
    }

    // Only print "can't find" messages when developer >= 1 and not in silent
    // mode (suppresses noise from optional external textures and missing
    // assets).
    if silent == 0 && (*(&raw const developer)).integer >= 1 {
        CON_Printf(
            PRINT_TERMONLY,
            c"%s: can't find %s\n".as_ptr(),
            c"FS_OpenFile_Internal".as_ptr(),
            filename,
        );
    }

    if !file.is_null() {
        *file = core::ptr::null_mut();
    }
    fs_filesize = -1;
    FS_LASTFILE_SOURCE[0] = 0;
    fs_filesize
}

/// `FS_LastFileSource` -- the OS path of the entry that satisfied the most
/// recent lookup, empty after a failed one.
#[no_mangle]
pub unsafe extern "C" fn FS_LastFileSource() -> *const c_char {
    (&raw const FS_LASTFILE_SOURCE).cast::<c_char>()
}

/// `FS_OpenFile`
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFile(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    fs_open_file_internal(FS_SEARCHPATHS, filename, file, path_id, 0, 0)
}

/// `FS_OpenFileInPak` -- pak members only, and silent because both callers
/// report the miss themselves.
unsafe fn fs_open_file_in_pak(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    fs_open_file_internal(FS_SEARCHPATHS, filename, file, path_id, 1, 1)
}

/// `FS_OpenFile_Silent`
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFile_Silent(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    fs_open_file_internal(FS_SEARCHPATHS, filename, file, path_id, 1, 0)
}

/// `FS_OpenPakFileFromPathID` -- the first pak member named `filename` among
/// the searchpaths carrying `path_id`, ignoring everything above them.  Lets
/// a caller prefer one source's copy of a name another source also has: a
/// Quake mode's sounds (path_id 0) over Hexen II's same-named ones (#997).
/// Silent; -1 with `*file` NULL when no such member exists.
#[no_mangle]
pub unsafe extern "C" fn FS_OpenPakFileFromPathID(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: c_uint,
) -> c_long {
    if !file.is_null() {
        *file = core::ptr::null_mut();
    }
    let mut search = FS_SEARCHPATHS;
    while !search.is_null() {
        let pak = (*search).pack;
        if (*search).path_id == path_id && !pak.is_null() {
            let key = hash_generate_key_string(&mut (*pak).hash, filename, 0);
            let mut i = hash_first(&mut (*pak).hash, key);
            while i != -1 {
                let entry = (*pak).files.add(i as usize);
                if q_strcasecmp((*entry).name.as_ptr(), filename) != 0 {
                    i = hash_next(&mut (*pak).hash, i);
                    continue;
                }
                fs_filesize = (*entry).filelen as c_long;
                file_from_pak = 1;
                q_strlcpy(
                    (&raw mut FS_LASTFILE_SOURCE).cast::<c_char>(),
                    (*pak).filename.as_ptr(),
                    MAX_OSPATH,
                );
                if file.is_null() {
                    return fs_filesize;
                }
                *file = fs_fopen((*pak).filename.as_ptr(), c"rb".as_ptr());
                if (*file).is_null() {
                    Sys_Error(c"Couldn't reopen %s".as_ptr(), (*pak).filename.as_ptr());
                }
                fseek(*file, (*entry).filepos as c_long, SEEK_SET);
                return fs_filesize;
            }
        }
        search = (*search).next;
    }
    -1
}

/// `FS_OpenFileHandle_Internal` -- `FS_OpenFile` for callers that read
/// incrementally, and the only way to read a DEFLATED archive entry, which no
/// `FILE *` can represent.
unsafe fn fs_open_file_handle_internal(
    filename: *const c_char,
    fh: *mut FSHandleC,
    path_id: *mut c_uint,
    silent: c_int,
) -> c_long {
    if fh.is_null() {
        return -1;
    }

    memset(fh.cast::<c_void>(), 0, core::mem::size_of::<FSHandleC>());

    let mut f: *mut LibcFile = core::ptr::null_mut();
    let len = fs_open_file_internal(FS_SEARCHPATHS, filename, &mut f, path_id, silent, 0);
    if len < 0 {
        return -1;
    }

    if !f.is_null() {
        (*fh).file = f;
        (*fh).pak = if file_from_pak != 0 { 1 } else { 0 };
        (*fh).start = ftell(f);
        (*fh).length = len;
        (*fh).pos = 0;
        return len;
    }

    // deflated archive entry
    (*fh).data = malloc(len as usize + 1).cast::<u8>();
    if (*fh).data.is_null() {
        CON_Printf(
            PRINT_TERMONLY,
            c"%s: out of memory for %s\n".as_ptr(),
            c"FS_OpenFileHandle_Internal".as_ptr(),
            filename,
        );
        return -1;
    }
    *(*fh).data.add(len as usize) = 0;

    if fs_zip_read_entry(FS_LASTZIP, FS_LASTZIPENTRY, (*fh).data.cast::<c_void>()) == 0 {
        CON_Printf(
            PRINT_TERMONLY,
            c"%s: corrupt deflate stream for %s in %s\n".as_ptr(),
            c"FS_OpenFileHandle_Internal".as_ptr(),
            filename,
            (*FS_LASTZIP).filename.as_ptr(),
        );
        free((*fh).data.cast::<c_void>());
        (*fh).data = core::ptr::null_mut();
        return -1;
    }

    (*fh).pak = 1; // it came out of packaged content
    (*fh).start = 0;
    (*fh).length = len;
    (*fh).pos = 0;
    len
}

/// `FS_OpenFileHandle`
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFileHandle(
    filename: *const c_char,
    fh: *mut FSHandleC,
    path_id: *mut c_uint,
) -> c_long {
    fs_open_file_handle_internal(filename, fh, path_id, 0)
}

/// `FS_OpenFileHandle_Silent` -- for optional content whose absence is normal.
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFileHandle_Silent(
    filename: *const c_char,
    fh: *mut FSHandleC,
    path_id: *mut c_uint,
) -> c_long {
    fs_open_file_handle_internal(filename, fh, path_id, 1)
}

/// `FS_FileExists`
#[no_mangle]
pub unsafe extern "C" fn FS_FileExists(
    filename: *const c_char,
    path_id: *mut c_uint,
) -> c_int {
    let ret = fs_open_file_internal(FS_SEARCHPATHS, filename, core::ptr::null_mut(), path_id, 1, 0);
    if ret < 0 {
        0
    } else {
        1
    }
}

/// A loose directory or an implicit one in a PAK/PK3. Called at map load,
/// not per image: a negative answer requires scanning all archive names.
#[no_mangle]
pub unsafe extern "C" fn FS_DirectoryExists(dirname: *const c_char) -> c_int {
    let len = strlen(dirname);
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut search = FS_SEARCHPATHS;
    while !search.is_null() {
        let pack = (*search).pack;
        let zip = (*search).zip;
        if !pack.is_null() || !zip.is_null() {
            let count = if !pack.is_null() {
                (*pack).numfiles
            } else {
                (*zip).numfiles
            };
            for i in 0..count as usize {
                let name = if !pack.is_null() {
                    (*(*pack).files.add(i)).name.as_ptr()
                } else {
                    (*(*zip).files.add(i)).name.as_ptr()
                };
                if q_strncasecmp(name, dirname, len) == 0 && *name.add(len) == b'/' as c_char {
                    return 1;
                }
            }
        } else {
            let base = (*search).filename.as_ptr();
            #[cfg(not(windows))]
            if FS_CaseKnownAbsent(base, dirname) != 0 {
                search = (*search).next;
                continue;
            }
            if q_snprintf(
                path.as_mut_ptr(),
                MAX_OSPATH,
                c"%s/%s".as_ptr(),
                base,
                dirname,
            ) < MAX_OSPATH as c_int
            {
                if Sys_FileType(path.as_ptr()) == FS_ENT_DIRECTORY {
                    return 1;
                }
                #[cfg(not(windows))]
                if FS_ResolveCasePath(base, dirname, path.as_mut_ptr()) != 0
                    && Sys_FileType(path.as_ptr()) == FS_ENT_DIRECTORY
                {
                    return 1;
                }
            }
        }
        search = (*search).next;
    }
    0
}

/// `FS_FileExistsInPak` -- is there a copy inside some pak, whether or not a
/// loose file is hiding it?  No syscalls, so ask it first.
#[no_mangle]
pub unsafe extern "C" fn FS_FileExistsInPak(
    filename: *const c_char,
    path_id: *mut c_uint,
) -> c_int {
    let ret = fs_open_file_in_pak(filename, core::ptr::null_mut(), path_id);
    if ret < 0 {
        0
    } else {
        1
    }
}

/// The file a Quake music name stands for: `quake/music/<leaf>` with one
/// plain file name after the prefix, or None.  Pure, so
/// tools/test_quake_music.py runs it with rustc.
fn fs_quake_music_leaf(name: &[u8]) -> Option<&[u8]> {
    const PREFIX: &[u8] = b"quake/music/";
    if name.len() <= PREFIX.len() || !name[..PREFIX.len()].eq_ignore_ascii_case(PREFIX) {
        return None;
    }
    let leaf = &name[PREFIX.len()..];
    if leaf[0] == b'.' || leaf.iter().any(|&c| c == b'/' || c == b'\\' || c == b':') {
        return None;
    }
    Some(leaf)
}

/// Quake's music (#1212).  Quake keeps its CD rips loose in
/// `<game>/music/trackNN.*`, which Ironwail's BGM_PlayCDtrack finds through
/// its search path (Quake/bgmusic.c).  Here the Quake install is no search
/// path -- only its PAKs are mounted, filtered -- and data1/music holds
/// Hexen II's rips of the same names, so Quake's are asked for by the
/// private name `quake/music/<leaf>` (bgmusic.c, for a Quake map) and found
/// in the Quake mode's own gamedir (userdir first, then the install), then in
/// the folder of the mounted Quake PAK (its id1).  -1 when none has it.
unsafe fn fs_quake_music_open(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    let name = core::slice::from_raw_parts(filename.cast::<u8>(), strlen(filename));
    let Some(leaf) = fs_quake_music_leaf(name) else {
        return -1;
    };
    let mut rel = [0 as c_char; MAX_QPATH];
    if leaf.len() + 7 >= MAX_QPATH {
        return -1;
    }
    core::ptr::copy_nonoverlapping(c"music/".as_ptr(), rel.as_mut_ptr(), 6);
    core::ptr::copy_nonoverlapping(leaf.as_ptr().cast::<c_char>(), rel.as_mut_ptr().add(6), leaf.len());

    let mut quakedir = [0 as c_char; MAX_OSPATH];
    q_strlcpy(quakedir.as_mut_ptr(), (&raw const FS_QUAKE_PAK).cast::<c_char>(), MAX_OSPATH);
    let slash = quakedir.iter().rposition(|&c| c == b'/' as c_char || c == b'\\' as c_char);
    match slash {
        Some(i) => quakedir[i] = 0,
        None => quakedir[0] = 0,
    }
    let mode_dir = FS_QuakeModeForGame((&raw const fs_gamedir_nopath).cast::<c_char>()) != FS_QUAKE_NONE;
    let dirs: [*const c_char; 3] = [
        if mode_dir { (&raw const FS_USERDIR).cast::<c_char>() } else { core::ptr::null() },
        if mode_dir { (&raw const FS_GAMEDIR).cast::<c_char>() } else { core::ptr::null() },
        quakedir.as_ptr(),
    ];
    let mut ospath = [0 as c_char; MAX_OSPATH];
    for dir in dirs {
        if dir.is_null() || *dir == 0 {
            continue;
        }
        q_snprintf(ospath.as_mut_ptr(), MAX_OSPATH, c"%s/%s".as_ptr(), dir, rel.as_ptr());
        let mut size = Sys_filesize(ospath.as_ptr());
        #[cfg(not(windows))]
        {
            if size < 0 && FS_ResolveCasePath(dir, rel.as_ptr(), ospath.as_mut_ptr()) != 0 {
                size = Sys_filesize(ospath.as_ptr());
            }
        }
        if size < 0 {
            continue;
        }
        fs_filesize = size;
        q_strlcpy((&raw mut FS_LASTFILE_SOURCE).cast::<c_char>(), ospath.as_ptr(), MAX_OSPATH);
        if !path_id.is_null() {
            *path_id = 0;
        }
        if file.is_null() {
            return size;
        }
        *file = fs_fopen(ospath.as_ptr(), c"rb".as_ptr());
        if (*file).is_null() {
            return -1;
        }
        return size;
    }
    -1
}

/// `FS_FileInGamedir` -- a readable loose file in fs_gamedir or fs_userdir,
/// never a pak member.
#[no_mangle]
pub unsafe extern "C" fn FS_FileInGamedir(filename: *const c_char) -> c_int {
    let mut ret = Sys_FileType(FS_MakePath(MAKEPATH_USERDIR, core::ptr::null_mut(), filename));
    if ret & FS_ENT_FILE != 0 {
        return 1;
    }

    ret = Sys_FileType(FS_MakePath(MAKEPATH_GAMEDIR, core::ptr::null_mut(), filename));
    if ret & FS_ENT_FILE != 0 {
        return 1;
    }

    0
}

/// `FS_UserdirHasFile` -- did the player put their own loose copy in the
/// userdir's `gamedir`?  False where there is no user directory, and false
/// where the userdir and the install directory are the same place.
#[no_mangle]
pub unsafe extern "C" fn FS_UserdirHasFile(
    gamedir: *const c_char,
    filename: *const c_char,
) -> c_int {
    if !do_userdirs() {
        return 0;
    }

    let mut userpath = [0 as c_char; MAX_OSPATH];
    let mut basepath = [0 as c_char; MAX_OSPATH];
    let mut ospath = [0 as c_char; MAX_OSPATH];

    FS_MakePath_BUF(
        MAKEPATH_USERBASE,
        core::ptr::null_mut(),
        userpath.as_mut_ptr(),
        MAX_OSPATH,
        gamedir,
    );
    FS_MakePath_BUF(
        MAKEPATH_BASEDIR,
        core::ptr::null_mut(),
        basepath.as_mut_ptr(),
        MAX_OSPATH,
        gamedir,
    );
    if strcmp(userpath.as_ptr(), basepath.as_ptr()) == 0 {
        return 0;
    }

    q_snprintf(
        ospath.as_mut_ptr(),
        MAX_OSPATH,
        c"%s/%s".as_ptr(),
        userpath.as_ptr(),
        filename,
    );
    if Sys_FileType(ospath.as_ptr()) & FS_ENT_FILE != 0 {
        return 1;
    }
    #[cfg(not(windows))]
    {
        if FS_ResolveCasePath(userpath.as_ptr(), filename, ospath.as_mut_ptr()) != 0 {
            return if Sys_FileType(ospath.as_ptr()) & FS_ENT_FILE != 0 {
                1
            } else {
                0
            };
        }
    }

    0
}

//============================================================================
// the searchpath and gamedir machinery
//============================================================================

/// `fsfind_t` from engine/h2shared/sys.h:49-52 -- the platform's directory
/// enumeration state plus the current name.  Passed by address to Sys_Find*,
/// which is why its layout matters.
#[repr(C)]
pub struct FSFindC {
    pub priv_: *mut c_void,
    pub name: [c_char; MAX_OSPATH],
}

const _: () = {
    assert!(core::mem::offset_of!(FSFindC, priv_) == 0);
    assert!(core::mem::offset_of!(FSFindC, name) == PTR_SIZE);
    assert!(core::mem::size_of::<FSFindC>() == align_up(PTR_SIZE + MAX_OSPATH, PTR_ALIGN));
};

// The asserts above only restate this file's own arithmetic; these let
// engine/rust/tests/abi_layout.c hold FSFindC against sys.h's fsfind_t as the
// target's C compiler lays it out, which is what catches a MAX_OSPATH that is
// not the C library's PATH_MAX (#1205).
#[no_mangle]
pub extern "C" fn FSFindC_sizeof() -> usize {
    core::mem::size_of::<FSFindC>()
}

#[no_mangle]
pub extern "C" fn FSFindC_alignof() -> usize {
    core::mem::align_of::<FSFindC>()
}

#[no_mangle]
pub extern "C" fn FSFindC_offsetof_priv() -> usize {
    core::mem::offset_of!(FSFindC, priv_)
}

#[no_mangle]
pub extern "C" fn FSFindC_offsetof_name() -> usize {
    core::mem::offset_of!(FSFindC, name)
}

#[no_mangle]
pub extern "C" fn QuakeFS_MAX_OSPATH() -> usize {
    MAX_OSPATH
}

#[cfg(feature = "sys_win")]
use crate::sys_win::{Sys_FindClose, Sys_FindFirstFile, Sys_FindNextFile};
#[cfg(not(feature = "sys_win"))]
extern "C" {
    fn Sys_FindClose(ctx: *mut FSFindC);
    fn Sys_FindFirstFile(
        ctx: *mut FSFindC,
        path: *const c_char,
        pattern: *const c_char,
    ) -> *const c_char;
    fn Sys_FindNextFile(ctx: *mut FSFindC) -> *const c_char;
}

extern "C" {
    fn Sys_mkdir(path: *const c_char, crash: c_int) -> c_int;
    fn qsort(
        base: *mut c_void,
        nmemb: usize,
        size: usize,
        compar: unsafe extern "C" fn(*const c_void, *const c_void) -> c_int,
    );
}

/// The `FSERR_MakePath_VABUF (…, "…%s…", …)` sites, without varargs: the tail
/// is formatted first and handed to the non-variadic builder the module owns.
/// The C's caller name and line number are passed through so an overflow reads
/// identically.
unsafe fn fserr_make_path_vabuf_pak(
    caller: *const c_char,
    linenum: c_int,
    base: c_int,
    buf: *mut c_char,
    siz: usize,
    index: c_int,
) -> *mut c_char {
    let mut tail = [0 as c_char; MAX_OSPATH];

    q_snprintf(tail.as_mut_ptr(), MAX_OSPATH, c"pak%i.pak".as_ptr(), index);
    fserr_make_path_buf(caller, linenum, base, buf, siz, tail.as_ptr())
}

unsafe fn fserr_make_path_vabuf_name(
    caller: *const c_char,
    linenum: c_int,
    base: c_int,
    buf: *mut c_char,
    siz: usize,
    name: *const c_char,
) -> *mut c_char {
    let mut tail = [0 as c_char; MAX_OSPATH];

    q_snprintf(tail.as_mut_ptr(), MAX_OSPATH, c"%s".as_ptr(), name);
    fserr_make_path_buf(caller, linenum, base, buf, siz, tail.as_ptr())
}

/// The preview and mount must see the same archives, including the cap.
unsafe fn fs_list_zips(
    scandir: *const c_char,
    names: &mut [[c_char; MAX_QPATH]; MAX_PK3_PER_DIR],
) -> usize {
    let mut find: FSFindC = core::mem::zeroed();
    let mut count = 0;
    let mut name = Sys_FindFirstFile((&raw mut find).cast(), scandir, c"*.pk3".as_ptr());
    while !name.is_null() {
        if count == MAX_PK3_PER_DIR {
            CON_Printf(
                PRINT_TERMONLY,
                c"WARNING: more than %i pk3 files in %s, ignoring the rest\n".as_ptr(),
                MAX_PK3_PER_DIR as c_int,
                scandir,
            );
            break;
        }
        q_strlcpy(names[count].as_mut_ptr(), name, MAX_QPATH);
        count += 1;
        name = Sys_FindNextFile((&raw mut find).cast());
    }
    Sys_FindClose((&raw mut find).cast());
    count
}

/// `FS_AddGameDirectory` -- set fs_gamedir/fs_userdir/fs_gamedir_nopath, add
/// the directory, then load every pak and every pk3 in it.  The C reaches the
/// userdir half with a `goto add_pakfile`; the loop here is the same control
/// flow (gamedir first, then the userdir when it is a different place).
unsafe fn fs_add_game_directory(dir: *const c_char, base_fs: c_int) {
    // The searchpaths change: an open lookup batch starts over (#1225).
    FS_LookupBatchInvalidate();
    let mut pakfile = [0 as c_char; MAX_OSPATH];
    let path_id: c_uint;
    let mut do_userdir = 0;

    qerr_strlcpy(
        c"FS_AddGameDirectory".as_ptr(),
        947,
        (&raw mut fs_gamedir_nopath).cast::<c_char>(),
        dir,
        MAX_QPATH,
    );
    fserr_make_path_buf(
        c"FS_AddGameDirectory".as_ptr(),
        949,
        MAKEPATH_BASEDIR,
        (&raw mut FS_GAMEDIR).cast::<c_char>(),
        MAX_OSPATH,
        dir,
    );
    fserr_make_path_buf(
        c"FS_AddGameDirectory".as_ptr(),
        951,
        MAKEPATH_USERBASE,
        (&raw mut FS_USERDIR).cast::<c_char>(),
        MAX_OSPATH,
        dir,
    );
    fs_quake_flavor_userdir(dir);

    // assign a path_id to this game directory
    if !FS_SEARCHPATHS.is_null() {
        path_id = (*FS_SEARCHPATHS).path_id << 1;
    } else {
        path_id = 1;
    }

    // Recorded where it is assigned rather than recomputed by walking the
    // searchpath later.
    if q_strcasecmp(dir, c"portals".as_ptr()) == 0 {
        FS_PORTALS_PATH_ID = path_id;
    }

    loop {
        // add any pak files in the format pak0.pak pak1.pak, ...; Hexen II
        // cannot stop at the first unavailable pak, since the mission pack has
        // only pak3 and hw only pak4.
        let mut i: c_int = 0;
        while i < 10 {
            let base = if do_userdir != 0 {
                MAKEPATH_USERDIR
            } else {
                MAKEPATH_GAMEDIR
            };
            fserr_make_path_vabuf_pak(
                c"FS_AddGameDirectory".as_ptr(),
                974,
                base,
                pakfile.as_mut_ptr(),
                MAX_OSPATH,
                i,
            );
            let pak = fs_load_pack_file(pakfile.as_ptr(), i, base_fs, FS_QUAKE_NONE, None);
            if !pak.is_null() {
                let search = Z_Malloc(
                    core::mem::size_of::<SearchPathC>() as c_int,
                    Z_MAINZONE,
                )
                .cast::<SearchPathC>();
                (*search).path_id = path_id;
                (*search).pack = pak;
                (*search).next = FS_SEARCHPATHS;
                FS_SEARCHPATHS = search;
            }
            i += 1;
        }

        // add any .pk3 archives in this directory, alphabetically.  Pushed
        // after the numbered paks and before the loose directory, so the
        // search order is loose files, then pk3s, then paks; within the pk3s
        // the alphabetically last wins, because each is pushed onto the head.
        {
            let mut zipnames = [[0 as c_char; MAX_QPATH]; MAX_PK3_PER_DIR];
            let scandir = if do_userdir != 0 {
                (&raw const FS_USERDIR).cast::<c_char>()
            } else {
                (&raw const FS_GAMEDIR).cast::<c_char>()
            };

            let numzips = fs_list_zips(scandir, &mut zipnames);

            // Sys_FindFirstFile makes no ordering promise -- readdir order is
            // filesystem order -- so sort rather than assume.
            if numzips > 1 {
                qsort(
                    zipnames.as_mut_ptr().cast::<c_void>(),
                    numzips,
                    MAX_QPATH,
                    fs_compare_zip_names,
                );
            }

            let mut j: usize = 0;
            while j < numzips {
                let base = if do_userdir != 0 {
                    MAKEPATH_USERDIR
                } else {
                    MAKEPATH_GAMEDIR
                };
                fserr_make_path_vabuf_name(
                    c"FS_AddGameDirectory".as_ptr(),
                    1028,
                    base,
                    pakfile.as_mut_ptr(),
                    MAX_OSPATH,
                    zipnames[j].as_ptr(),
                );
                let zip = fs_load_zip_file(pakfile.as_ptr(), base_fs, None);
                if !zip.is_null() {
                    let search = Z_Malloc(
                        core::mem::size_of::<SearchPathC>() as c_int,
                        Z_MAINZONE,
                    )
                    .cast::<SearchPathC>();
                    (*search).path_id = path_id;
                    (*search).zip = zip;
                    (*search).next = FS_SEARCHPATHS;
                    FS_SEARCHPATHS = search;
                }
                j += 1;
            }
        }

        // add the directory itself, ~after~ the paks in it, so a loose file
        // overrides the packaged copy.
        let search =
            Z_Malloc(core::mem::size_of::<SearchPathC>() as c_int, Z_MAINZONE).cast::<SearchPathC>();
        if do_userdir != 0 {
            qerr_strlcpy(
                c"FS_AddGameDirectory".as_ptr(),
                1048,
                (*search).filename.as_mut_ptr(),
                (&raw const FS_USERDIR).cast::<c_char>(),
                MAX_OSPATH,
            );
        } else {
            qerr_strlcpy(
                c"FS_AddGameDirectory".as_ptr(),
                1049,
                (*search).filename.as_mut_ptr(),
                (&raw const FS_GAMEDIR).cast::<c_char>(),
                MAX_OSPATH,
            );
        }
        (*search).path_id = path_id;
        (*search).next = FS_SEARCHPATHS;
        FS_SEARCHPATHS = search;

        if do_userdir != 0 {
            return;
        }
        do_userdir = 1;

        // add the user's directory to the search path and its paks too, but
        // only where that is a different place from the install directory.
        if !do_userdirs() || strcmp((&raw const FS_GAMEDIR).cast::<c_char>(), (&raw const FS_USERDIR).cast::<c_char>()) == 0 {
            return;
        }
        Sys_mkdir((&raw const FS_USERDIR).cast::<c_char>(), 1);
    }
}

use crate::zone::Cache_Flush;

extern "C" {
    /// quakefs_target.c -- the per-target predicates and hooks this module uses
    /// instead of naming a symbol some binary does not have.
    fn QuakeFS_TargetIsH2W() -> c_int;
    fn QuakeFS_TargetIsH2WIntegrated() -> c_int;
    fn QuakeFS_TargetSetHwServerinfo(dir: *const c_char);

    /// engine/hexen2/host.h -- `qboolean host_initialized`.
    static host_initialized: c_int;
    fn strstr(haystack: *const c_char, needle: *const c_char) -> *mut c_char;
}

/// `_PRINT_NORMAL` -- what the C's `Con_Printf (fmt, ...)` macro passes.
const PRINT_NORMAL: c_uint = 0;

/// `set_hw_dir` (`quakefs.c:1142-1153`, H2W only) -- the H2W server's way of
/// pointing the gamedir variables at "hw".  The `#ifdef SERVERONLY`
/// serverinfo write inside it is the hwsv-only hook.
unsafe fn set_hw_dir() {
    qerr_strlcpy(
        c"set_hw_dir".as_ptr(),
        1143,
        (&raw mut fs_gamedir_nopath).cast::<c_char>(),
        c"hw".as_ptr(),
        MAX_QPATH,
    );
    fserr_make_path_buf(
        c"set_hw_dir".as_ptr(),
        1145,
        MAKEPATH_BASEDIR,
        (&raw mut FS_GAMEDIR).cast::<c_char>(),
        MAX_OSPATH,
        c"hw".as_ptr(),
    );
    fserr_make_path_buf(
        c"set_hw_dir".as_ptr(),
        1147,
        MAKEPATH_USERBASE,
        (&raw mut FS_USERDIR).cast::<c_char>(),
        MAX_OSPATH,
        c"hw".as_ptr(),
    );
    QuakeFS_TargetSetHwServerinfo(c"hw".as_ptr());
}

/// `FS_HWGamedir` (H2W_INTEGRATED only in the C).  A wire string must be one
/// safe directory component: not empty, not a path, not traversal, not a
/// reserved local base directory, and only [A-Za-z0-9_.-].
#[no_mangle]
pub unsafe extern "C" fn FS_HWGamedir(dir: *const c_char) -> c_int {
    // The searchpaths change: an open lookup batch starts over (#1225).
    FS_LookupBatchInvalidate();
    let mut p = dir.cast::<u8>();

    if *p == 0
        || strlen(dir) >= MAX_QPATH
        || strcmp(dir, c".".as_ptr()) == 0
        || !strstr(dir, c"..".as_ptr()).is_null()
        || q_strcasecmp(dir, c"data1".as_ptr()) == 0
        || q_strcasecmp(dir, c"portals".as_ptr()) == 0
    {
        return 0;
    }
    while *p != 0 {
        let c = *p;
        let ok = (c >= b'a' && c <= b'z')
            || (c >= b'A' && c <= b'Z')
            || (c >= b'0' && c <= b'9')
            || c == b'_'
            || c == b'-'
            || c == b'.';
        if !ok {
            return 0;
        }
        p = p.add(1);
    }

    if FS_HW_SAVED_PATHS.is_null() {
        // Keep the local game's paths alive, but out of the server's search
        // order; only temporary HW/mod entries above the base are freed.
        FS_HW_SAVED_PATHS = FS_SEARCHPATHS;
        q_strlcpy(
            (&raw mut FS_HW_SAVED_GAME).cast::<c_char>(),
            (&raw const fs_gamedir_nopath).cast::<c_char>(),
            MAX_QPATH,
        );
        q_strlcpy(
            (&raw mut FS_HW_SAVED_GAMEDIR).cast::<c_char>(),
            (&raw const FS_GAMEDIR).cast::<c_char>(),
            MAX_OSPATH,
        );
        q_strlcpy(
            (&raw mut FS_HW_SAVED_USERDIR).cast::<c_char>(),
            (&raw const FS_USERDIR).cast::<c_char>(),
            MAX_OSPATH,
        );
        FS_HW_SAVED_FLAGS = gameflags;
        FS_SEARCHPATHS = FS_BASE_SEARCHPATHS;
    } else {
        fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);
    }
    Cache_Flush();
    fs_add_game_directory(c"hw".as_ptr(), 0);
    if q_strcasecmp(dir, c"hw".as_ptr()) != 0 {
        fs_add_game_directory(dir, 0);
    }
    1
}

/// `FS_HWRestore` -- put the local game's searchpath back, as it was before
/// the H2W server took the gamedir over.
#[no_mangle]
pub unsafe extern "C" fn FS_HWRestore() {
    // The searchpaths change: an open lookup batch starts over (#1225).
    FS_LookupBatchInvalidate();
    if FS_HW_SAVED_PATHS.is_null() {
        return;
    }
    Cache_Flush();
    fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);
    FS_SEARCHPATHS = FS_HW_SAVED_PATHS;
    FS_HW_SAVED_PATHS = core::ptr::null_mut();
    gameflags = FS_HW_SAVED_FLAGS;
    q_strlcpy(
        (&raw mut fs_gamedir_nopath).cast::<c_char>(),
        (&raw const FS_HW_SAVED_GAME).cast::<c_char>(),
        MAX_QPATH,
    );
    q_strlcpy(
        (&raw mut FS_GAMEDIR).cast::<c_char>(),
        (&raw const FS_HW_SAVED_GAMEDIR).cast::<c_char>(),
        MAX_OSPATH,
    );
    q_strlcpy(
        (&raw mut FS_USERDIR).cast::<c_char>(),
        (&raw const FS_HW_SAVED_USERDIR).cast::<c_char>(),
        MAX_OSPATH,
    );
}

/// `FS_Gamedir` -- set the gamedir and path to a different directory.  Hexen II
/// uses it for `-game`; HexenWorld calls it on every map change from
/// CL_ParseServerData and from SV_Gamedir_f, which is why the three reserved
/// names below exist at all.
#[no_mangle]
pub unsafe extern "C" fn FS_Gamedir(dir: *const c_char) {
    // The searchpaths change: an open lookup batch starts over (#1225).
    FS_LookupBatchInvalidate();
    if *dir == 0
        || strcmp(dir, c".".as_ptr()) == 0
        || !strstr(dir, c"..".as_ptr()).is_null()
        || !strstr(dir, c"/".as_ptr()).is_null()
        || !strstr(dir, c"\\".as_ptr()).is_null()
        || !strstr(dir, c":".as_ptr()).is_null()
    {
        if *(&raw const host_initialized) == 0 {
            Sys_Error(c"gamedir should be a single directory name, not a path\n".as_ptr());
        } else {
            CON_Printf(
                PRINT_NORMAL,
                c"gamedir should be a single directory name, not a path\n".as_ptr(),
            );
            return;
        }
    }

    if q_strcasecmp((&raw const fs_gamedir_nopath).cast::<c_char>(), dir) == 0 {
        return; // still the same
    }

    // free up any current game dir info: the top searchpath dir will be hw and
    // any gamedirs set by this very procedure are removed.
    fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);

    // flush all data, so it will be forced to reload
    Cache_Flush();
    // The listings stay correct on their own (each use re-stats); this only
    // frees the old game's directories, which are no longer searched.
    #[cfg(not(windows))]
    QuakeFS_CaseCacheFlush();

    // check for reserved gamedirs
    if q_strcasecmp(dir, c"hw".as_ptr()) == 0 {
        if QuakeFS_TargetIsH2W() != 0 {
            // the hw server went back to pure hw: adjust our variables
            set_hw_dir();
        } else if QuakeFS_TargetIsH2WIntegrated() != 0 {
            // The HexenWorld client lives inside a plain Hexenwail launch whose
            // base searchpaths were built for data1; the server-directed
            // gamedir has to be mounted now or every model, sound and map it
            // references -- hw/pak4.pak especially -- is unresolvable.
            fs_add_game_directory(dir, 0);
        } else {
            // hw is reserved for hexenworld only; hexen2 should not use it
            CON_Printf(
                PRINT_NORMAL,
                c"WARNING: Gamedir not set to hw :\nIt is reserved for HexenWorld.\n".as_ptr(),
            );
        }
        return;
    }

    if q_strcasecmp(dir, c"portals".as_ptr()) == 0 {
        // hw must stay above portals in the hierarchy; hypothetical for h2
        if QuakeFS_TargetIsH2W() != 0 {
            set_hw_dir();
        }
        return;
    }

    if q_strcasecmp(dir, c"data1".as_ptr()) == 0 {
        // hypothetical: no hw mod is supposed to do this
        if QuakeFS_TargetIsH2W() != 0 {
            set_hw_dir();
        }
        return;
    }

    // a new gamedir: let's set it here
    fs_add_game_directory(dir, 0);
    // change the *gamedir serverinfo properly (hwsv only; a no-op elsewhere)
    QuakeFS_TargetSetHwServerinfo(dir);
}

//============================================================================
// writing: save files, screenshots, config
//============================================================================
#[cfg(feature = "sys_win")]
use crate::sys_win::Sys_CopyFile;
#[cfg(not(feature = "sys_win"))]
extern "C" {
    fn Sys_CopyFile(frompath: *const c_char, topath: *const c_char) -> c_int;
}

extern "C" {
    /// The fatal diagnostic, whose C name differs per build: H2W has no
    /// Host_Error symbol at all (hexenworld/server/host.h:62 makes it a macro
    /// for SV_Error).  quakefs_variadic.c picks the name, so this module never
    /// references either one directly.
    fn QuakeFS_TargetHostError(fmt: *const c_char, ...) -> !;
    fn fwrite(ptr: *const c_void, size: usize, n: usize, f: *mut LibcFile) -> usize;
}

/// `COPY_READ_BUFSIZE` from quakefs.c:1297.
const COPY_READ_BUFSIZE: usize = 8192;

/// `FS_CopyFile` -- copy a file, creating the destination's directories.  
/// Reachable from the background save worker, so it must stay free of zone
/// allocation and console output: FS_CreatePath only needs a mutable copy,
/// which the stack provides, and the caller reports failures with both paths.
#[no_mangle]
pub unsafe extern "C" fn FS_CopyFile(
    frompath: *const c_char,
    topath: *const c_char,
) -> c_int {
    let mut tmp = [0 as c_char; MAX_OSPATH];

    if frompath.is_null() || topath.is_null() {
        return 1;
    }
    if q_strlcpy(tmp.as_mut_ptr(), topath, MAX_OSPATH) >= MAX_OSPATH {
        return 1;
    }
    // create directories up to the dest file
    let err = FS_CreatePath(tmp.as_mut_ptr());
    if err != 0 {
        return err;
    }

    Sys_CopyFile(frompath, topath)
}

/// `FS_WriteFileFromHandle` -- copy an already-open file's first `size` bytes
/// to a path, creating directories as needed.
#[no_mangle]
pub unsafe extern "C" fn FS_WriteFileFromHandle(
    fromfile: *mut LibcFile,
    topath: *const c_char,
    size: usize,
) -> c_int {
    let mut buf = [0 as c_char; COPY_READ_BUFSIZE];
    let mut tmp = [0 as c_char; MAX_OSPATH];

    if fromfile.is_null() || topath.is_null() {
        CON_Printf(
            PRINT_NORMAL,
            c"%s: null input\n".as_ptr(),
            c"FS_WriteFileFromHandle".as_ptr(),
        );
        return 1;
    }
    if q_strlcpy(tmp.as_mut_ptr(), topath, MAX_OSPATH) >= MAX_OSPATH {
        CON_Printf(
            PRINT_NORMAL,
            c"%s: path too long\n".as_ptr(),
            c"FS_WriteFileFromHandle".as_ptr(),
        );
        return 1;
    }

    // create directories up to the dest file
    let err = FS_CreatePath(tmp.as_mut_ptr());
    if err != 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"%s: unable to create directory\n".as_ptr(),
            c"FS_WriteFileFromHandle".as_ptr(),
        );
        return err;
    }

    let out = fs_fopen(topath, c"wb".as_ptr());
    if out.is_null() {
        // The C names the path first and the function second here, which is
        // the wrong way round; kept as written.
        CON_Printf(
            PRINT_NORMAL,
            c"%s: unable to create %s\n".as_ptr(),
            topath,
            c"FS_WriteFileFromHandle".as_ptr(),
        );
        return 1;
    }

    let mut remaining = size;
    while remaining != 0 {
        let count = if remaining < COPY_READ_BUFSIZE {
            remaining
        } else {
            COPY_READ_BUFSIZE
        };

        if fread(buf.as_mut_ptr().cast::<c_void>(), 1, count, fromfile) != count {
            break;
        }
        if fwrite(buf.as_ptr().cast::<c_void>(), 1, count, out) != count {
            break;
        }

        remaining -= count;
    }

    fclose(out);

    if remaining == 0 {
        0
    } else {
        1
    }
}

/// `FS_WriteFile` -- write a buffer under the user's gamedir.
#[no_mangle]
pub unsafe extern "C" fn FS_WriteFile(
    filename: *const c_char,
    data: *const c_void,
    len: usize,
) -> c_int {
    let mut name = [0 as c_char; MAX_OSPATH];
    let mut err: c_int = 0;

    FS_MakePath_BUF(
        MAKEPATH_USERDIR,
        &mut err,
        name.as_mut_ptr(),
        MAX_OSPATH,
        filename,
    );
    if err != 0 {
        QuakeFS_TargetHostError(
            c"%s: %d: string buffer overflow!".as_ptr(),
            c"FS_WriteFile".as_ptr(),
            1359,
        );
    }

    let f = fs_fopen(name.as_ptr(), c"wb".as_ptr());
    if f.is_null() {
        CON_Printf(PRINT_NORMAL, c"Error opening %s\n".as_ptr(), filename);
        return 1;
    }

    CON_Printf(
        PRINT_TERMONLY,
        c"%s: %s\n".as_ptr(),
        c"FS_WriteFile".as_ptr(),
        name.as_ptr(),
    );
    let size = fwrite(data, 1, len, f);
    fclose(f);
    FS_LookupBatchInvalidate();
    if size != len {
        CON_Printf(PRINT_NORMAL, c"Error in writing %s\n".as_ptr(), filename);
        return 1;
    }
    0
}

/// `FS_CreatePath` -- make every directory component under the user's path.
/// The path must either name a file or end in a separator when the full path
/// is meant to exist.
#[no_mangle]
pub unsafe extern "C" fn FS_CreatePath(path: *mut c_char) -> c_int {
    let mut err: c_int = 0;

    if path.is_null() || *path == 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"%s: no path!\n".as_ptr(),
            c"FS_CreatePath".as_ptr(),
        );
        return 1;
    }

    if !strstr(path, c"..".as_ptr()).is_null() {
        CON_Printf(
            PRINT_NORMAL,
            c"Relative pathnames are not allowed.\n".as_ptr(),
        );
        return 1;
    }

    let userdir = (*host_parms).userdir;
    let offset = strlen(userdir);
    if offset != 0 && strstr(path, userdir) != path {
        Sys_Error(c"Attempted to create a directory out of user's path".as_ptr());
    }

    let mut ofs = path.add(offset);
    if *ofs == 0 {
        return 0; // not necessarily an error
    }
    // check for the path separator after the userdir
    if is_dir_separator(*ofs) {
        ofs = ofs.add(1);
    } else if offset != 0 {
        // if the userdir itself has no trailing separator either, then it is a
        // bad path
        if !is_dir_separator(*userdir.add(offset - 1)) {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: bad path\n".as_ptr(),
                c"FS_CreatePath".as_ptr(),
            );
            return 1;
        }
    }

    while *ofs != 0 {
        let c = *ofs;
        if is_dir_separator(c) {
            // create the directory
            *ofs = 0;
            err = Sys_mkdir(path, 0);
            *ofs = c;
            if err != 0 {
                break;
            }
        }
        ofs = ofs.add(1);
    }

    err
}

//============================================================================
// the load layer
//============================================================================
use crate::zone::{Cache_Alloc, Hunk_AllocName, Hunk_TempAlloc};

extern "C" {
    fn QuakeFS_TargetBeginDisc();
    fn QuakeFS_TargetEndDisc();
    /// engine/h2shared/common.h:101 -- the basename used as a hunk tag.
    fn COM_FileBase(input: *const c_char, out: *mut c_char, outsize: usize);
}

/// `FS_AllocLoadBuffer` -- the allocation half of a load, split out so the
/// archive path can obtain a buffer by exactly the same rules before inflating
/// into it (uhexen2-pzha).
unsafe fn fs_alloc_load_buffer(path: *const c_char, usehunk: c_int, len: c_long) -> *mut u8 {
    // Every allocator below but malloc takes an int size, and the terminator
    // write at the end indexes by the full long.  A loose file past 2 GB
    // would truncate len+1 to a small or negative int, get a buffer to
    // match, and then write the terminator gigabytes past it.  The zip path
    // already refuses entries over 0x7fffffff, and len+1 has to fit the int
    // as well, so the line is one byte lower here (r37 audit, bug 23).
    if len < 0 || len >= 0x7fff_ffff {
        Sys_Error(
            c"%s: %s is too large to load (%ld bytes)".as_ptr(),
            c"FS_AllocLoadBuffer".as_ptr(),
            path,
            len,
        );
    }

    let mut base = [0 as c_char; 32];

    // extract the file's base name for the hunk tag
    COM_FileBase(path, base.as_mut_ptr(), 32);

    let buf: *mut c_void = match usehunk {
        LOADFILE_HUNK => Hunk_AllocName(len as c_int + 1, base.as_ptr()),
        LOADFILE_TEMPHUNK => Hunk_TempAlloc(len as c_int + 1),
        LOADFILE_ZONE => Z_Malloc(len as c_int + 1, ZONE_NUM),
        LOADFILE_CACHE => Cache_Alloc(LOADCACHE, len as c_int + 1, base.as_ptr()),
        LOADFILE_STACK => {
            if len < LOADSIZE {
                LOADBUF.cast::<c_void>()
            } else {
                Hunk_TempAlloc(len as c_int + 1)
            }
        }
        LOADFILE_MALLOC => malloc(len as usize + 1),
        _ => {
            Sys_Error(
                c"%s: bad usehunk".as_ptr(),
                c"FS_AllocLoadBuffer".as_ptr(),
            );
        }
    };

    if buf.is_null() {
        Sys_Error(
            c"%s: not enough space for %s".as_ptr(),
            c"FS_AllocLoadBuffer".as_ptr(),
            path,
        );
    }

    let bytes = buf.cast::<u8>();
    *bytes.add(len as usize) = 0;
    bytes
}

/// `FS_ReadIntoBuffer` -- allocate, read the whole thing, and define every
/// byte even when the read comes up short.
unsafe fn fs_read_into_buffer(
    h: *mut LibcFile,
    path: *const c_char,
    usehunk: c_int,
    len: c_long,
) -> *mut u8 {
    let buf = fs_alloc_load_buffer(path, usehunk, len);

    QuakeFS_TargetBeginDisc();
    let nread = fread(buf.cast::<c_void>(), 1, len as usize, h);
    fclose(h);
    QuakeFS_TargetEndDisc();

    // A short read means the promised length and the bytes that arrived
    // disagree.  Every caller sizes its parsing from fs_filesize rather than
    // from what was read, so the gap has to be filled: Hunk_AllocName hands
    // back zeroed memory but malloc, Cache_Alloc and the STACK buffer do not,
    // and on those paths the tail would be whatever the allocator held.
    // Deliberately not an error -- the loaders' contract is unchanged.
    // uhexen2-huys.
    if nread < len as usize {
        memset(
            buf.add(nread).cast::<c_void>(),
            0,
            len as usize - nread,
        );
        CON_Printf(
            PRINT_TERMONLY,
            c"WARNING: %s: short read on %s (%lu of %ld bytes)\n".as_ptr(),
            c"FS_ReadIntoBuffer".as_ptr(),
            path,
            nread as core::ffi::c_ulong,
            len,
        );
    }

    buf
}

/// `FS_ReadZipIntoBuffer` -- inflate the DEFLATED entry the preceding
/// FS_OpenFile left in fs_lastzip.  Allocates by the same rules, so from the
/// caller's side only the bytes' origin differs.
unsafe fn fs_read_zip_into_buffer(
    path: *const c_char,
    usehunk: c_int,
    len: c_long,
) -> *mut u8 {
    let buf = fs_alloc_load_buffer(path, usehunk, len);

    QuakeFS_TargetBeginDisc();
    if fs_zip_read_entry(FS_LASTZIP, FS_LASTZIPENTRY, buf.cast::<c_void>()) == 0 {
        // Matches FS_ReadIntoBuffer's short-read contract rather than
        // erroring: callers size their parsing from fs_filesize, so the buffer
        // has to be fully defined either way.
        memset(buf.cast::<c_void>(), 0, len as usize);
        CON_Printf(
            PRINT_TERMONLY,
            c"WARNING: %s: corrupt deflate stream for %s in %s\n".as_ptr(),
            c"FS_ReadZipIntoBuffer".as_ptr(),
            path,
            (*FS_LASTZIP).filename.as_ptr(),
        );
    }
    QuakeFS_TargetEndDisc();

    buf
}

/// `FS_LoadFile`
unsafe fn fs_load_file(
    path: *const c_char,
    usehunk: c_int,
    path_id: *mut c_uint,
) -> *mut u8 {
    let mut h: *mut LibcFile = core::ptr::null_mut();

    // look for it in the filesystem or pack files
    let len = fs_open_file_internal(FS_SEARCHPATHS, path, &mut h, path_id, 0, 0);
    if len < 0 {
        return core::ptr::null_mut();
    }

    if h.is_null() {
        // deflated archive entry -- inflate rather than read
        return fs_read_zip_into_buffer(path, usehunk, len);
    }

    fs_read_into_buffer(h, path, usehunk, len)
}

/// `FS_LoadHunkFileFromOSPath` -- load a loose file by its OS path, with the
/// same state left behind that the searchpath path leaves.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadHunkFileFromOSPath(ospath: *const c_char) -> *mut u8 {
    let len = Sys_filesize(ospath);
    if len < 0 {
        return core::ptr::null_mut();
    }
    let h = fs_fopen(ospath, c"rb".as_ptr());
    if h.is_null() {
        return core::ptr::null_mut();
    }

    // Callers read fs_filesize, file_from_pak and FS_LastFileSource() as state
    // left behind by the load: PR_LoadProgs uses fs_filesize three times, so a
    // stale one there corrupts the CRC and the bounds check silently.
    fs_filesize = len;
    file_from_pak = 0;
    q_strlcpy(
        (&raw mut FS_LASTFILE_SOURCE).cast::<c_char>(),
        ospath,
        MAX_OSPATH,
    );

    fs_read_into_buffer(h, ospath, LOADFILE_HUNK, len)
}

/// `FS_LoadHunkFile`
#[no_mangle]
pub unsafe extern "C" fn FS_LoadHunkFile(path: *const c_char, path_id: *mut c_uint) -> *mut u8 {
    fs_load_file(path, LOADFILE_HUNK, path_id)
}

/// `FS_LoadHunkFileFromPak` -- pak members only, with the provenance state
/// left naming the pak rather than the loose file it stepped over.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadHunkFileFromPak(
    path: *const c_char,
    path_id: *mut c_uint,
) -> *mut u8 {
    let mut h: *mut LibcFile = core::ptr::null_mut();

    let len = fs_open_file_in_pak(path, &mut h, path_id);
    if len < 0 {
        return core::ptr::null_mut();
    }

    if h.is_null() {
        // deflated archive entry -- inflate rather than read
        return fs_read_zip_into_buffer(path, LOADFILE_HUNK, len);
    }

    fs_read_into_buffer(h, path, LOADFILE_HUNK, len)
}

/// `FS_LoadZoneFile`
#[no_mangle]
pub unsafe extern "C" fn FS_LoadZoneFile(
    path: *const c_char,
    zone_id: c_int,
    path_id: *mut c_uint,
) -> *mut u8 {
    ZONE_NUM = zone_id;
    fs_load_file(path, LOADFILE_ZONE, path_id)
}

/// `FS_LoadTempFile`
#[no_mangle]
pub unsafe extern "C" fn FS_LoadTempFile(path: *const c_char, path_id: *mut c_uint) -> *mut u8 {
    fs_load_file(path, LOADFILE_TEMPHUNK, path_id)
}

/// `FS_LoadCacheFile` -- the client-only cache variant.  The C compiles it
/// out of the dedicated builds entirely; here it exists but is unreachable
/// there, and its only target-only symbol (Cache_Alloc) is the zone port's.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadCacheFile(
    path: *const c_char,
    cu: *mut CacheUserC,
    path_id: *mut c_uint,
) {
    LOADCACHE = cu;
    fs_load_file(path, LOADFILE_CACHE, path_id);
}

/// `FS_LoadStackFile` -- uses the temp hunk when the file is larger than the
/// caller's buffer.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadStackFile(
    path: *const c_char,
    buffer: *mut c_void,
    bufsize: c_long,
    path_id: *mut c_uint,
) -> *mut u8 {
    LOADBUF = buffer.cast::<u8>();
    LOADSIZE = bufsize;
    fs_load_file(path, LOADFILE_STACK, path_id)
}

/// `FS_LoadMallocFile` -- returns malloc'd memory.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadMallocFile(
    path: *const c_char,
    path_id: *mut c_uint,
) -> *mut u8 {
    fs_load_file(path, LOADFILE_MALLOC, path_id)
}

//============================================================================
// listing: the search path, and the tab-completion name list
//============================================================================
#[cfg(feature = "sys_win")]
use crate::sys_win::Sys_ListDirectories;
#[cfg(not(feature = "sys_win"))]
extern "C" {
    fn Sys_ListDirectories(
        path: *const c_char,
        dirs: *mut [c_char; 64],
        maxdirs: c_int,
    ) -> c_int;
}
use crate::zone::Z_Strdup;

extern "C" {
    /// common.h:107 -- the rotating-buffer formatter.  A C variadic; calling
    /// one is stable, only defining one is not.
    fn va(format: *const c_char, ...) -> *mut c_char;
    fn q_strncasecmp(a: *const c_char, b: *const c_char, n: usize) -> c_int;
    fn strncmp(a: *const c_char, b: *const c_char, n: usize) -> c_int;
    fn strchr(s: *const c_char, c: c_int) -> *mut c_char;
}

/// `MAX_GAMEDIRS` from quakefs.c:2240 -- how many subdirectories "game" probes.
const MAX_GAMEDIRS: usize = 128;

/// `FS_ListSearchSubdirs` -- enumerate subdirectories of `relpath` across the
/// loose (non-archive) searchpath entries, highest priority first, skipping
/// case-insensitive duplicates.
#[no_mangle]
pub unsafe extern "C" fn FS_ListSearchSubdirs(
    relpath: *const c_char,
    dirs: *mut [c_char; 64],
    maxdirs: c_int,
) -> c_int {
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut buf = [[0 as c_char; 64]; 64];
    let mut count: c_int = 0;

    if relpath.is_null() || dirs.is_null() || maxdirs <= 0 {
        return 0;
    }

    let mut search = FS_SEARCHPATHS;
    while !search.is_null() && count < maxdirs {
        // Archives are skipped, pk3s as well as paks: a zip searchpath has
        // no filename, and listing "/<relpath>" from the filesystem root
        // would offer whatever directories happen to live there.
        if !(*search).pack.is_null() || !(*search).zip.is_null() {
            search = (*search).next;
            continue;
        }
        q_snprintf(
            path.as_mut_ptr(),
            MAX_OSPATH,
            c"%s/%s".as_ptr(),
            (*search).filename.as_ptr(),
            relpath,
        );
        let n = Sys_ListDirectories(path.as_ptr(), buf.as_mut_ptr(), 64);
        let mut i: c_int = 0;
        while i < n && count < maxdirs {
            let mut dup = 0;
            let mut j: c_int = 0;
            while j < count {
                if q_strcasecmp((*dirs.add(j as usize)).as_ptr(), buf[i as usize].as_ptr()) == 0 {
                    dup = 1;
                    break;
                }
                j += 1;
            }
            if dup == 0 {
                q_strlcpy(
                    (*dirs.add(count as usize)).as_mut_ptr(),
                    buf[i as usize].as_ptr(),
                    64,
                );
                count += 1;
            }
            i += 1;
        }
        search = (*search).next;
    }

    count
}

/// `FS_Path_f` -- print the search path.
#[allow(dead_code)] // registered by FS_Init, which is the next group
unsafe extern "C" fn fs_path_f() {
    CON_Printf(PRINT_NORMAL, c"Current search path:\n".as_ptr());

    let mut s = FS_SEARCHPATHS;
    while !s.is_null() {
        if s == FS_BASE_SEARCHPATHS {
            CON_Printf(PRINT_NORMAL, c"----------\n".as_ptr());
        }
        if !(*s).pack.is_null() {
            CON_Printf(
                PRINT_NORMAL,
                c"%s (%i files)\n".as_ptr(),
                (*(*s).pack).filename.as_ptr(),
                (*(*s).pack).numfiles,
            );
        } else if !(*s).zip.is_null() {
            // A pk3 has no filename of its own: name the archive.
            CON_Printf(
                PRINT_NORMAL,
                c"%s (%i files)\n".as_ptr(),
                (*(*s).zip).filename.as_ptr(),
                (*(*s).zip).numfiles,
            );
        } else {
            CON_Printf(PRINT_NORMAL, c"%s\n".as_ptr(), (*s).filename.as_ptr());
        }
        s = (*s).next;
    }
}

/// `FS_FreeNameList` -- release the names the last scan handed out.
#[no_mangle]
pub unsafe extern "C" fn FS_FreeNameList() {
    while LISTNAME_COUNT != 0 {
        LISTNAME_COUNT -= 1;
        Z_Free(LISTNAMES[LISTNAME_COUNT as usize].cast::<c_void>());
    }
}

/// `addListName` -- add one already-trimmed name, skipping case-insensitive
/// duplicates.  Returns 0 when skipped, the new count when added, or -1 when
/// the list is full.
unsafe fn add_list_name(name: *const c_char) -> c_int {
    if LISTNAME_COUNT >= MAX_LISTNAMES as c_int {
        CON_Printf(
            PRINT_NORMAL,
            c"WARNING: reached maximum number of names to list\n".as_ptr(),
        );
        return -1;
    }

    let mut j: c_int = 0;
    while j < LISTNAME_COUNT {
        if q_strcasecmp(LISTNAMES[j as usize], name) == 0 {
            return 0; // duplicated name.  skip.
        }
        j += 1;
    }

    LISTNAMES[LISTNAME_COUNT as usize] = Z_Strdup(name);
    LISTNAME_COUNT += 1;
    LISTNAME_COUNT
}

/// `addFileName` -- prefix-filter a filename, strip its extension and add it.
/// The prefix is matched with the extension still on, which is what the
/// maplist command has always done.
unsafe fn add_file_name(
    filename: *const c_char,
    partial: *const c_char,
    len_partial: usize,
    ext: *const c_char,
) -> c_int {
    let mut cur_name = [0 as c_char; MAX_QPATH];
    let extlen = strlen(ext);

    if len_partial != 0 && q_strncasecmp(partial, filename, len_partial) != 0 {
        return 0; // doesn't match the prefix.  skip.
    }

    let len = q_strlcpy(cur_name.as_mut_ptr(), filename, MAX_QPATH);
    if len >= MAX_QPATH {
        return 0; // truncated: not a name we could hand back
    }
    if len <= extlen {
        return 0;
    }

    let len = len - extlen;
    if q_strcasecmp((&raw const cur_name).cast::<c_char>().add(len), ext) != 0 {
        return 0;
    }

    cur_name[len] = 0;

    add_list_name(cur_name.as_ptr())
}

// Unix fnmatch must not reject mixed-case loose maps before add_file_name
// sees them. Windows wildcards already ignore case.
const BSP_GLOB: &CStr = if cfg!(windows) { c"*.bsp" } else { c"*.[bB][sS][pP]" };

/// `FS_ScanFilesEx` -- walk every searchpath collecting files with the given
/// extension.  `subdir` names a directory below the gamedir, or is NULL to
/// scan the root, in which case pak entries in subdirectories are ignored.
unsafe fn fs_scan_files_ex(
    subdir: *const c_char,
    ext: *const c_char,
    prefix: *const c_char,
    pre_len: usize,
    reset: c_int,
) {
    let mut pakdir = [0 as c_char; MAX_QPATH];
    let mut pattern = [0 as c_char; MAX_QPATH];

    if reset != 0 {
        FS_FreeNameList();
    }

    pakdir[0] = 0;
    if !subdir.is_null() {
        q_snprintf(
            pakdir.as_mut_ptr(),
            MAX_QPATH,
            c"%s/".as_ptr(),
            subdir,
        );
    }
    let dirlen = strlen(pakdir.as_ptr());
    let glob = if strcmp(ext, c".bsp".as_ptr()) == 0 {
        BSP_GLOB.as_ptr()
    } else {
        q_snprintf(pattern.as_mut_ptr(), MAX_QPATH, c"*%s".as_ptr(), ext);
        pattern.as_ptr()
    };

    let mut search = FS_SEARCHPATHS;
    while !search.is_null() {
        if !(*search).pack.is_null() {
            let mut i: c_int = 0;
            while i < (*(*search).pack).numfiles {
                let mut name = (*(*(*search).pack).files.add(i as usize)).name.as_ptr();

                if dirlen != 0 {
                    if strncmp(pakdir.as_ptr(), name, dirlen) != 0 {
                        i += 1;
                        continue;
                    }
                    name = name.add(dirlen);
                } else if !strchr(name, b'/' as c_int).is_null() {
                    // gamedir root only
                    i += 1;
                    continue;
                }

                if add_file_name(name, prefix, pre_len, ext) < 0 {
                    return;
                }
                i += 1;
            }
        } else if !(*search).zip.is_null() {
            // A mounted .pk3 lists its members the way a pak does.  Without
            // this branch a zip searchpath fell through to the loose-file
            // scan below with an empty filename, so maplist, the map menu,
            // randmap and the demo/cfg/sky listings saw nothing inside any
            // pk3 and globbed "/maps" at the filesystem root instead.
            let zip = (*search).zip;
            let mut i: c_int = 0;
            while i < (*zip).numfiles {
                let mut name = (*(*zip).files.add(i as usize)).name.as_ptr();

                if dirlen != 0 {
                    if strncmp(pakdir.as_ptr(), name, dirlen) != 0 {
                        i += 1;
                        continue;
                    }
                    name = name.add(dirlen);
                } else if !strchr(name, b'/' as c_int).is_null() {
                    // gamedir root only
                    i += 1;
                    continue;
                }

                if add_file_name(name, prefix, pre_len, ext) < 0 {
                    return;
                }
                i += 1;
            }
        } else {
            let mut find: FSFindC = core::mem::zeroed();
            let mut findname = Sys_FindFirstFile(
                (&raw mut find).cast(),
                if !subdir.is_null() {
                    va(
                        c"%s/%s".as_ptr(),
                        (*search).filename.as_ptr(),
                        subdir,
                    )
                } else {
                    (*search).filename.as_ptr()
                },
                glob,
            );
            while !findname.is_null() {
                if add_file_name(findname, prefix, pre_len, ext) < 0 {
                    Sys_FindClose((&raw mut find).cast());
                    return;
                }
                findname = Sys_FindNextFile((&raw mut find).cast());
            }
            Sys_FindClose((&raw mut find).cast());
        }
        search = (*search).next;
    }
}

/// `FS_ScanFiles` -- the common case: one extension, starting a fresh list.
unsafe fn fs_scan_files(
    subdir: *const c_char,
    ext: *const c_char,
    prefix: *const c_char,
    pre_len: usize,
) {
    fs_scan_files_ex(subdir, ext, prefix, pre_len, 1);
}

/// `fillMatches` -- hand the scanned names to a tab-completion caller in the
/// ListCommands() shape: fill `buf[pos+i]`, return the count added.
unsafe fn fill_matches(buf: *mut *const c_char, pos: c_int) -> c_int {
    if buf.is_null() {
        return 0;
    }

    let mut i: c_int = 0;
    while i < LISTNAME_COUNT {
        if pos + i >= MAX_MATCHES {
            break;
        }
        *buf.add((pos + i) as usize) = LISTNAMES[i as usize];
        i += 1;
    }

    i
}

/// The `strlen(prefix)` the listers hand to the scanner.
#[inline]
unsafe fn prefix_len(prefix: *const c_char) -> usize {
    if prefix.is_null() {
        0
    } else {
        strlen(prefix)
    }
}

/// `ListMaps`
#[no_mangle]
pub unsafe extern "C" fn ListMaps(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, prefix_len(prefix));
    fill_matches(buf, pos)
}

/// `ListDemos`
#[no_mangle]
pub unsafe extern "C" fn ListDemos(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    fs_scan_files(core::ptr::null(), c".dem".as_ptr(), prefix, prefix_len(prefix));
    fill_matches(buf, pos)
}

/// `ListCfgs`
#[no_mangle]
pub unsafe extern "C" fn ListCfgs(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    fs_scan_files(core::ptr::null(), c".cfg".as_ptr(), prefix, prefix_len(prefix));
    fill_matches(buf, pos)
}

/// `ListSkies` -- the union of png, tga and pcx `_rt` faces with the suffix
/// trimmed; the right face is enough to offer a name.
#[no_mangle]
pub unsafe extern "C" fn ListSkies(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    let pre_len = prefix_len(prefix);

    fs_scan_files_ex(c"gfx/env".as_ptr(), c"_rt.png".as_ptr(), prefix, pre_len, 1);
    fs_scan_files_ex(c"gfx/env".as_ptr(), c"_rt.tga".as_ptr(), prefix, pre_len, 0);
    fs_scan_files_ex(c"gfx/env".as_ptr(), c"_rt.pcx".as_ptr(), prefix, pre_len, 0);
    fill_matches(buf, pos)
}

/// `ListSaves` -- directories directly under the userdir holding an info.dat,
/// which is the same test Host_Loadgame_f applies before it reads one.
#[no_mangle]
pub unsafe extern "C" fn ListSaves(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    let mut alldirs = [[0 as c_char; MAX_QPATH]; MAX_GAMEDIRS];
    let mut path = [0 as c_char; MAX_OSPATH];
    let pre_len = prefix_len(prefix);

    FS_FreeNameList();

    let numdirs = Sys_ListDirectories(
        (&raw const FS_USERDIR).cast::<c_char>(),
        alldirs.as_mut_ptr(),
        MAX_GAMEDIRS as c_int,
    );

    let mut i: c_int = 0;
    while i < numdirs {
        if pre_len != 0
            && q_strncasecmp(prefix, alldirs[i as usize].as_ptr(), pre_len) != 0
        {
            i += 1;
            continue;
        }
        q_snprintf(
            path.as_mut_ptr(),
            MAX_OSPATH,
            c"%s/%s/info.dat".as_ptr(),
            (&raw const FS_USERDIR).cast::<c_char>(),
            alldirs[i as usize].as_ptr(),
        );
        if Sys_FileType(path.as_ptr()) != FS_ENT_FILE {
            i += 1;
            continue;
        }
        if add_list_name(alldirs[i as usize].as_ptr()) < 0 {
            break;
        }
        i += 1;
    }

    fill_matches(buf, pos)
}

//============================================================================
// the getters
//============================================================================

/// `FS_GetBasedir`
#[no_mangle]
pub unsafe extern "C" fn FS_GetBasedir() -> *const c_char {
    fs_basedir_ptr()
}

/// `FS_GetUserbase`
#[no_mangle]
pub unsafe extern "C" fn FS_GetUserbase() -> *const c_char {
    (*host_parms).userdir
}

/// `FS_GetGamedir`
#[no_mangle]
pub unsafe extern "C" fn FS_GetGamedir() -> *const c_char {
    (&raw const FS_GAMEDIR).cast::<c_char>()
}

/// `FS_GetUserdir`
#[no_mangle]
pub unsafe extern "C" fn FS_GetUserdir() -> *const c_char {
    (&raw const FS_USERDIR).cast::<c_char>()
}

/// `FS_GetPortalsPathID`
#[no_mangle]
pub unsafe extern "C" fn FS_GetPortalsPathID() -> c_uint {
    FS_PORTALS_PATH_ID
}

/// `FS_GetGamedirPathID` -- the path_id of the gamedir added last, which is
/// the one fs_gamedir names; 0 before any gamedir exists.
#[no_mangle]
pub unsafe extern "C" fn FS_GetGamedirPathID() -> c_uint {
    if FS_SEARCHPATHS.is_null() {
        0
    } else {
        (*FS_SEARCHPATHS).path_id
    }
}

//============================================================================
// the FS_* stdio replacements
//============================================================================
// These exist so a caller can read non-sequentially from a file reopened on a
// pak member, where the stream's own position says nothing about where the
// member starts.  A DEFLATED archive entry has no stream at all, so the same
// handle also covers memory-backed reads -- which is why every one of these
// checks `fh->data` before touching `fh->file`.

/// `SEEK_CUR` from stdio.h (SEEK_SET and SEEK_END are above).
const SEEK_CUR: c_int = 1;
/// `EOF` from stdio.h.
const EOF: c_int = -1;
/// `EBADF`, `EFAULT` and `EINVAL` from errno.h -- 9, 14 and 22 on Linux, the
/// same in mingw's and Emscripten's errno.h, which is what the C passes to
/// `errno` here.
const EBADF: c_int = 9;
const EFAULT: c_int = 14;
const EINVAL: c_int = 22;

// errno's address is the C library's: glibc, musl and Emscripten spell it
// __errno_location, Darwin and FreeBSD __error (the first macOS link failed on
// the glibc name, #340), OpenBSD and NetBSD __errno, the CRT _errno.  EBADF,
// EFAULT and EINVAL above are 9, 14 and 22 on all of them.
#[cfg(all(unix, not(any(target_os = "macos", target_os = "ios", target_os = "freebsd",
                        target_os = "dragonfly", target_os = "openbsd", target_os = "netbsd"))))]
extern "C" {
    #[link_name = "__errno_location"]
    fn errno_location() -> *mut c_int;
}
#[cfg(any(target_os = "macos", target_os = "ios", target_os = "freebsd", target_os = "dragonfly"))]
extern "C" {
    #[link_name = "__error"]
    fn errno_location() -> *mut c_int;
}
#[cfg(any(target_os = "openbsd", target_os = "netbsd"))]
extern "C" {
    #[link_name = "__errno"]
    fn errno_location() -> *mut c_int;
}
#[cfg(windows)]
extern "C" {
    #[link_name = "_errno"]
    fn errno_location() -> *mut c_int;
}

/// Set `errno`, the way the C's `errno = EBADF` does.
#[inline]
unsafe fn set_errno(value: c_int) {
    *errno_location() = value;
}

extern "C" {
    fn clearerr(f: *mut LibcFile);
    fn ferror(f: *mut LibcFile) -> c_int;
    fn fgetc(f: *mut LibcFile) -> c_int;
    fn fgets(s: *mut c_char, size: c_int, f: *mut LibcFile) -> *mut c_char;
}

/// `FS_fread`
#[no_mangle]
pub unsafe extern "C" fn FS_fread(
    ptr: *mut c_void,
    size: usize,
    nmemb: usize,
    fh: *mut FSHandleC,
) -> usize {
    if fh.is_null() {
        set_errno(EBADF);
        return 0;
    }
    if ptr.is_null() {
        set_errno(EFAULT);
        return 0;
    }
    if size == 0 || nmemb == 0 {
        // no error, just zero bytes wanted
        set_errno(0);
        return 0;
    }

    let mut byte_size: c_long = (nmemb * size) as c_long;
    if byte_size > (*fh).length - (*fh).pos {
        // just read to end
        byte_size = (*fh).length - (*fh).pos;
    }
    let bytes_read: c_long;
    if !(*fh).data.is_null() {
        // inflated archive entry, already in memory
        memcpy(
            ptr,
            (*fh).data.add((*fh).pos as usize).cast::<c_void>(),
            byte_size as usize,
        );
        bytes_read = byte_size;
    } else {
        bytes_read = fread(ptr, 1, byte_size as usize, (*fh).file) as c_long;
    }
    (*fh).pos += bytes_read;

    // fread() must return the number of elements read, not the total number
    // of bytes.  A partially read last element still counts as whole.
    let mut nmemb_read = (bytes_read as usize) / size;
    if (bytes_read as usize) % size != 0 {
        nmemb_read += 1;
    }

    nmemb_read
}

/// `FS_fseek`
#[no_mangle]
pub unsafe extern "C" fn FS_fseek(fh: *mut FSHandleC, offset: c_long, whence: c_int) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }

    // the relative file position shouldn't be smaller than zero or bigger
    // than the filesize
    let mut offset = offset;
    match whence {
        SEEK_SET => {}
        SEEK_CUR => offset += (*fh).pos,
        SEEK_END => offset = (*fh).length + offset,
        _ => {
            set_errno(EINVAL);
            return -1;
        }
    }

    if offset < 0 {
        set_errno(EINVAL);
        return -1;
    }

    if offset > (*fh).length {
        // just seek to end
        offset = (*fh).length;
    }

    if (*fh).data.is_null() {
        let ret = fseek((*fh).file, (*fh).start + offset, SEEK_SET);
        if ret < 0 {
            return ret;
        }
    }

    (*fh).pos = offset;
    0
}

/// `FS_fclose`
#[no_mangle]
pub unsafe extern "C" fn FS_fclose(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    if !(*fh).data.is_null() {
        free((*fh).data.cast::<c_void>());
        (*fh).data = core::ptr::null_mut();
        return 0;
    }
    fclose((*fh).file)
}

/// `FS_ftell`
#[no_mangle]
pub unsafe extern "C" fn FS_ftell(fh: *mut FSHandleC) -> c_long {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    (*fh).pos
}

/// `FS_rewind`
#[no_mangle]
pub unsafe extern "C" fn FS_rewind(fh: *mut FSHandleC) {
    if fh.is_null() {
        return;
    }
    if (*fh).data.is_null() {
        clearerr((*fh).file);
        fseek((*fh).file, (*fh).start, SEEK_SET);
    }
    (*fh).pos = 0;
}

/// `FS_feof`
#[no_mangle]
pub unsafe extern "C" fn FS_feof(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    if (*fh).pos >= (*fh).length {
        return -1;
    }
    0
}

/// `FS_ferror`
#[no_mangle]
pub unsafe extern "C" fn FS_ferror(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    if !(*fh).data.is_null() {
        // a memory-backed handle has no stream to fault
        return 0;
    }
    ferror((*fh).file)
}

/// `FS_fgetc`
#[no_mangle]
pub unsafe extern "C" fn FS_fgetc(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return EOF;
    }
    if (*fh).pos >= (*fh).length {
        return EOF;
    }
    if !(*fh).data.is_null() {
        let c = *(*fh).data.add((*fh).pos as usize);
        (*fh).pos += 1;
        return c as c_int;
    }
    (*fh).pos += 1;
    fgetc((*fh).file)
}

/// `FS_fgets`
#[no_mangle]
pub unsafe extern "C" fn FS_fgets(
    s: *mut c_char,
    size: c_int,
    fh: *mut FSHandleC,
) -> *mut c_char {
    if FS_feof(fh) != 0 {
        return core::ptr::null_mut();
    }

    let mut size = size;
    if size as c_long > ((*fh).length - (*fh).pos) + 1 {
        size = ((*fh).length - (*fh).pos + 1) as c_int;
    }

    if !(*fh).data.is_null() {
        // same contract as fgets(): copy up to and including the first
        // newline, stop at size-1 bytes, always NUL-terminate.
        if size < 2 {
            return core::ptr::null_mut();
        }
        let mut i: c_int = 0;
        while i < size - 1 && (*fh).pos < (*fh).length {
            let c = *(*fh).data.add((*fh).pos as usize) as c_char;
            (*fh).pos += 1;
            *s.add(i as usize) = c;
            i += 1;
            if c as u8 == b'\n' {
                break;
            }
        }
        *s.add(i as usize) = 0;
        return if i != 0 { s } else { core::ptr::null_mut() };
    }

    let ret = fgets(s, size, (*fh).file);
    (*fh).pos = ftell((*fh).file) - (*fh).start;

    ret
}

/// `FS_filelength`
#[no_mangle]
pub unsafe extern "C" fn FS_filelength(fh: *mut FSHandleC) -> c_long {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    (*fh).length
}

//============================================================================
// the mod commands
//============================================================================
#[cfg(feature = "cmd")]
use crate::cmd::{Cbuf_AddText, Cbuf_Clear, Cmd_AddCommand, Cmd_Argc, Cmd_Argv};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cbuf_AddText(text: *const c_char);
    fn Cbuf_Clear();
    fn Cmd_AddCommand(cmd_name: *const c_char, function: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> c_int;
    fn Cmd_Argv(arg: c_int) -> *const c_char;
}
#[cfg(feature = "cvar")]
use crate::cvar::{Cvar_FindVar, Cvar_RegisterVariable, Cvar_SetQuick, Cvar_SetROM, Cvar_VariableString};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_FindVar(var_name: *const c_char) -> *mut CvarC;
    fn Cvar_RegisterVariable(variable: *mut CvarC);
    fn Cvar_SetQuick(var: *mut CvarC, value: *const c_char);
    fn Cvar_SetROM(var_name: *const c_char, value: *const c_char);
    fn Cvar_VariableString(var_name: *const c_char) -> *const c_char;
}

extern "C" {
    /// engine/h2shared/common.h:89, 112.
    fn COM_CheckParm(parm: *const c_char) -> c_int;
    fn COM_StrCompare(arg1: *const c_void, arg2: *const c_void) -> c_int;
    fn atoi(s: *const c_char) -> c_int;
    fn rand() -> c_int;
    fn Sys_DoubleTime() -> f64;
    /// The other hooks this group needs.
    fn QuakeFS_TargetHasClientCommands() -> c_int;
    fn QuakeFS_TargetOldProtocolRequest() -> c_int;
    fn QuakeFS_TargetClientReset();
    fn QuakeFS_TargetClientClearState();
    fn QuakeFS_TargetClientReinit();
    fn QuakeFS_TargetGameUnusable() -> *const c_char;
    /// Whether this build has a console of its own, which exists only after
    /// FS_Init: the client.  The servers' console is the terminal.
    fn QuakeFS_TargetHasConsole() -> c_int;
    /// Also true for a graphical build started with -dedicated.
    fn Zone_TargetDedicated() -> c_int;
    /// Where Quake's data belongs instead of `game`/`-game`: the client's
    /// Mods > Quake, or a server's -quakemaps.
    fn QuakeFS_TargetQuakeDataHint() -> *const c_char;
    fn QuakeFS_TargetVidLock();
    fn QuakeFS_TargetStartupScript() -> *const c_char;
    fn QuakeFS_TargetGameArgs(choice: *mut c_char, size: usize) -> c_int;
    fn QuakeFS_TargetShowList(num: c_int, list: *const *const c_char);
}

/// `BSPVERSION`, `BSP2VERSION`, `HEADER_LUMPS` and `LUMP_ENTITIES` from
/// common/bspfile.h:57-65.  BSP2's version is the four characters "BSP2"
/// read as a little-endian int, spelled the way the header spells it.
const BSPVERSION: c_int = 29;
const BSP2VERSION: c_int =
    (b'B' as c_int) << 0 | (b'S' as c_int) << 8 | (b'P' as c_int) << 16 | (b'2' as c_int) << 24;
const HEADER_LUMPS: usize = 15;
const LUMP_ENTITIES: usize = 0;

/// `lump_t` from common/bspfile.h:59-63.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct LumpC {
    pub fileofs: c_int,
    pub filelen: c_int,
}

/// `dheader_t` from common/bspfile.h:91-96.  Both BSP formats this engine
/// loads share it: version 29 and BSP2 differ in the width of node, leaf and
/// edge records, never in the header.
#[repr(C)]
pub struct DHeaderC {
    pub version: c_int,
    pub lumps: [LumpC; HEADER_LUMPS],
}

const _: () = {
    assert!(core::mem::size_of::<LumpC>() == 8);
    assert!(core::mem::offset_of!(DHeaderC, version) == 0);
    assert!(core::mem::offset_of!(DHeaderC, lumps) == 4);
    assert!(core::mem::size_of::<DHeaderC>() == 4 + HEADER_LUMPS * 8);
};

/// `BigShort` from common/q_endian.h -- a byte swap on a little-endian host.
#[inline]
fn big_short(v: u16) -> u16 {
    #[cfg(target_endian = "little")]
    {
        v.swap_bytes()
    }
    #[cfg(target_endian = "big")]
    {
        v
    }
}

/// `FS_IsGamedir` -- does `dir` under `basedir` look like game data?  Gamecode
/// (progs.dat or hwprogs.dat), any pak0..pak9, any .pk3, or a maps/ directory
/// holding at least one .bsp.
#[no_mangle]
pub unsafe extern "C" fn FS_IsGamedir(basedir: *const c_char, dir: *const c_char) -> c_int {
    let mut path = [0 as c_char; MAX_OSPATH];

    q_snprintf(
        path.as_mut_ptr(),
        MAX_OSPATH,
        c"%s/%s/progs.dat".as_ptr(),
        basedir,
        dir,
    );
    if Sys_FileType(path.as_ptr()) == FS_ENT_FILE {
        return 1;
    }

    // ...or hwprogs.dat: a HexenWorld mod carries gamecode just as much as a
    // Hexen II one does (uhexen2-3m0h).
    q_snprintf(
        path.as_mut_ptr(),
        MAX_OSPATH,
        c"%s/%s/hwprogs.dat".as_ptr(),
        basedir,
        dir,
    );
    if Sys_FileType(path.as_ptr()) == FS_ENT_FILE {
        return 1;
    }

    let mut i: c_int = 0;
    while i < 10 {
        q_snprintf(
            path.as_mut_ptr(),
            MAX_OSPATH,
            c"%s/%s/pak%d.pak".as_ptr(),
            basedir,
            dir,
            i,
        );
        if Sys_FileType(path.as_ptr()) == FS_ENT_FILE {
            return 1;
        }
        i += 1;
    }

    // ...or any .pk3: a mod shipped as a single archive is still a mod
    // (uhexen2-pzha).  Unlike the pak probe this cannot be a fixed set of
    // names.
    q_snprintf(
        path.as_mut_ptr(),
        MAX_OSPATH,
        c"%s/%s".as_ptr(),
        basedir,
        dir,
    );
    let mut find: FSFindC = core::mem::zeroed();
    let findname = Sys_FindFirstFile((&raw mut find).cast(), path.as_ptr(), c"*.pk3".as_ptr());
    let found = !findname.is_null();
    Sys_FindClose((&raw mut find).cast());
    if found {
        return 1;
    }

    // ...or a maps/ directory holding at least one .bsp: a pure map pack
    // ships no gamecode and no archive, but it is still a mod the player
    // dropped in (uhexen2-3m0h).  The .bsp probe matters -- a bare maps/
    // directory, or one holding only .lit or .ent sidecars, is not a map pack.
    q_snprintf(
        path.as_mut_ptr(),
        MAX_OSPATH,
        c"%s/%s/maps".as_ptr(),
        basedir,
        dir,
    );
    if Sys_FileType(path.as_ptr()) != FS_ENT_DIRECTORY {
        return 0;
    }

    let mut find: FSFindC = core::mem::zeroed();
    let findname = Sys_FindFirstFile((&raw mut find).cast(), path.as_ptr(), BSP_GLOB.as_ptr());
    let found = !findname.is_null();
    Sys_FindClose((&raw mut find).cast());

    if found {
        1
    } else {
        0
    }
}

/// Examine one search path without opening or inflating the member.
unsafe fn fs_campaign_progs(search: *mut SearchPathC, paks_only: c_int) -> bool {
    fs_open_file_internal(
        search, c"progs.dat".as_ptr(), core::ptr::null_mut(), core::ptr::null_mut(), 1, paks_only,
    ) >= 0
}

/// Start below any mods. Visit each portals root in mount order: its
/// archives beat the previous root's loose files; its loose directory
/// beats all its archives. Nothing is linked into the live game.
#[no_mangle]
pub unsafe extern "C" fn FS_ProbeCampaigns(loose: *mut c_int) -> c_int {
    let mut flags = 0;
    let mut packed = false;
    if !loose.is_null() {
        packed = fs_campaign_progs(FS_BASE_NOMP_SEARCHPATHS, 1);
        *loose = (packed && fs_campaign_progs(FS_BASE_NOMP_SEARCHPATHS, 0) && file_from_pak == 0) as c_int;
        *loose.add(1) = *loose;
    }

    let roots = [fs_basedir_ptr(), (*host_parms).userdir];
    for (r, root) in roots.into_iter().enumerate() {
        if r != 0 && strcmp(roots[0], root) == 0 {
            break;
        }
        let mut entry: SearchPathC = core::mem::zeroed();
        let dir = entry.filename.as_mut_ptr();
        if q_snprintf(dir, MAX_OSPATH, c"%s/portals".as_ptr(), root) >= MAX_OSPATH as c_int
            || Sys_FileType(dir) != FS_ENT_DIRECTORY
        {
            continue;
        }
        let mut zips = [[0 as c_char; MAX_QPATH]; MAX_PK3_PER_DIR];
        let count = fs_list_zips(dir, &mut zips);
        let mut path = [0 as c_char; MAX_OSPATH];
        for i in 0..10 + count {
            if i < 10 {
                if (loose.is_null() && i != 3)
                    || q_snprintf(path.as_mut_ptr(), MAX_OSPATH, c"%s/pak%i.pak".as_ptr(), dir, i as c_int)
                        >= MAX_OSPATH as c_int
                {
                    continue;
                }
                entry.pack = fs_load_pack_file(path.as_ptr(), i as c_int, 1, FS_QUAKE_NONE, Some(&mut flags));
            } else {
                if q_snprintf(path.as_mut_ptr(), MAX_OSPATH, c"%s/%s".as_ptr(), dir, zips[i - 10].as_ptr())
                    >= MAX_OSPATH as c_int
                {
                    continue;
                }
                entry.zip = fs_load_zip_file(path.as_ptr(), 1, Some(&mut flags));
            }
            if entry.pack.is_null() && entry.zip.is_null() {
                continue;
            }
            if !loose.is_null() && fs_campaign_progs(&raw mut entry, 1) {
                packed = true;
                *loose.add(1) = 0;
            }
            if !entry.pack.is_null() {
                fs_free_pack(entry.pack);
                entry.pack = core::ptr::null_mut();
            } else {
                fs_free_zip(entry.zip);
                entry.zip = core::ptr::null_mut();
            }
            if loose.is_null() && flags & GAME_PORTALS != 0 {
                return 1;
            }
        }
        if !loose.is_null() && packed && fs_campaign_progs(&raw mut entry, 0) {
            *loose.add(1) = 1;
        }
    }
    (flags & GAME_PORTALS != 0) as c_int
}

/// `ListGames` -- everything Host_Game_f accepts: data1 unconditionally,
/// portals when installed, and every other game data directory under both
/// roots.
#[no_mangle]
pub unsafe extern "C" fn ListGames(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    let mut alldirs = [[0 as c_char; MAX_QPATH]; MAX_GAMEDIRS];
    let pre_len = prefix_len(prefix);

    FS_FreeNameList();

    // fs_basedir, not host_parms->basedir: Host_Game_f resolves its argument
    // against the former, which -basedir moves (uhexen2-5mhd).
    if pre_len == 0 || q_strncasecmp(prefix, c"data1".as_ptr(), pre_len) == 0 {
        add_list_name(c"data1".as_ptr());
    }

    if (pre_len == 0 || q_strncasecmp(prefix, c"portals".as_ptr(), pre_len) == 0)
        && FS_ProbeCampaigns(core::ptr::null_mut()) != 0
    {
        add_list_name(c"portals".as_ptr());
    }

    // Both roots: a gamedir under the userdir mounts exactly as one under the
    // basedir does, and addListName de-duplicates case-insensitively.  The
    // second pass is skipped where the two are the same directory
    // (uhexen2-3m0h).
    let mut numdirs = Sys_ListDirectories(
        fs_basedir_ptr(),
        alldirs.as_mut_ptr(),
        MAX_GAMEDIRS as c_int,
    );
    if strcmp(fs_basedir_ptr(), (*host_parms).userdir) != 0 {
        numdirs += Sys_ListDirectories(
            (*host_parms).userdir,
            alldirs.as_mut_ptr().add(numdirs as usize),
            MAX_GAMEDIRS as c_int - numdirs,
        );
    }

    let mut i: c_int = 0;
    while i < numdirs {
        let dir = alldirs[i as usize].as_ptr();

        // hw holds HexenWorld's data, which only the hwcl/hwsv binaries can
        // use; the single player client has nothing to do with it
        if q_strcasecmp(dir, c"hw".as_ptr()) == 0 || q_strcasecmp(dir, c"portals".as_ptr()) == 0 {
            i += 1;
            continue;
        }
        if pre_len != 0 && q_strncasecmp(prefix, dir, pre_len) != 0 {
            i += 1;
            continue;
        }
        if FS_IsGamedir(fs_basedir_ptr(), dir) == 0
            && FS_IsGamedir((*host_parms).userdir, dir) == 0
        {
            i += 1;
            continue;
        }
        if add_list_name(dir) < 0 {
            break;
        }
        i += 1;
    }

    fill_matches(buf, pos)
}

/// The `Cmd_Argc() > 1 ? Cmd_Argv(1) : NULL` preamble every lister command
/// shares.
#[inline]
unsafe fn cmd_prefix_arg() -> (*const c_char, usize) {
    if Cmd_Argc() > 1 {
        let prefix = Cmd_Argv(1);
        (prefix, strlen(prefix))
    } else {
        (core::ptr::null(), 0)
    }
}

/// The shared tail of maplist/skies/games: nothing found, else sort and show.
unsafe fn show_name_list(empty_msg: *const c_char, found_fmt: *const c_char) {
    if LISTNAME_COUNT == 0 {
        CON_Printf(PRINT_NORMAL, empty_msg);
        return;
    }

    CON_Printf(PRINT_NORMAL, found_fmt, LISTNAME_COUNT);
    if LISTNAME_COUNT > 1 {
        qsort(
            (&raw mut LISTNAMES).cast::<c_void>(),
            LISTNAME_COUNT as usize,
            PTR_SIZE,
            com_str_compare_thunk,
        );
    }
    QuakeFS_TargetShowList(LISTNAME_COUNT, (&raw const LISTNAMES).cast::<*const c_char>());
    CON_Printf(PRINT_NORMAL, c"\n".as_ptr());

    FS_FreeNameList();
}

/// `COM_StrCompare` is a C function, so it cannot be passed to `qsort`
/// directly through a Rust `unsafe extern "C" fn` item without naming it; this
/// thunk is the one place that does.
unsafe extern "C" fn com_str_compare_thunk(a: *const c_void, b: *const c_void) -> c_int {
    COM_StrCompare(a, b)
}

/// `FS_Maplist_f`
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_Maplist_f() {
    let (prefix, pre_len) = cmd_prefix_arg();

    fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, pre_len);
    show_name_list(
        c"No maps found.\n\n".as_ptr(),
        c"Found %d maps:\n\n".as_ptr(),
    );
}

/// `FS_BuildMapList` -- the scan maplist and randmap already do, exposed so
/// the maps browser menu can drive it too (uhexen2-a5nn.13).  The names live
/// in the shared scan storage until FS_FreeNameList or the next scan.
#[no_mangle]
pub unsafe extern "C" fn FS_BuildMapList(prefix: *const c_char) -> c_int {
    fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, prefix_len(prefix));

    if LISTNAME_COUNT > 1 {
        qsort(
            (&raw mut LISTNAMES).cast::<c_void>(),
            LISTNAME_COUNT as usize,
            PTR_SIZE,
            com_str_compare_thunk,
        );
    }

    LISTNAME_COUNT
}

/// `FS_MapListName`
#[no_mangle]
pub unsafe extern "C" fn FS_MapListName(i: c_int) -> *const c_char {
    if i < 0 || i >= LISTNAME_COUNT {
        return core::ptr::null();
    }
    LISTNAMES[i as usize]
}

/// `FS_MapTitle_Quoted` -- walk to a quoted value, stopping at '}' so the
/// scan cannot leave worldspawn for the next entity.
unsafe fn fs_map_title_quoted(
    mut p: *const c_char,
    out: *mut c_char,
    outsize: usize,
) -> *const c_char {
    let mut n: usize = 0;

    while *p != 0 && *p != b'"' as c_char && *p != b'}' as c_char {
        p = p.add(1);
    }
    if *p != b'"' as c_char {
        return core::ptr::null();
    }
    p = p.add(1);
    while *p != 0 && *p != b'"' as c_char {
        if n + 1 < outsize {
            *out.add(n) = *p;
            n += 1;
        }
        p = p.add(1);
    }
    if *p != b'"' as c_char {
        return core::ptr::null();
    }
    *out.add(n) = 0;
    p.add(1)
}

/// `FS_GetMapTitle` -- the worldspawn "message" key of maps/<name>.bsp, which
/// is what the maps browser lists instead of a filename.
#[no_mangle]
pub unsafe extern "C" fn FS_GetMapTitle(
    mapname: *const c_char,
    out: *mut c_char,
    outsize: usize,
) -> c_int {
    let mut path = [0 as c_char; MAX_QPATH];
    let mut buf = [0 as c_char; 8192];
    let mut key = [0 as c_char; 64];
    let mut val = [0 as c_char; 256];

    if out.is_null() || outsize == 0 {
        return 0;
    }
    *out = 0;
    if mapname.is_null() || *mapname == 0 {
        return 0;
    }

    q_snprintf(
        path.as_mut_ptr(),
        MAX_QPATH,
        c"maps/%s.bsp".as_ptr(),
        mapname,
    );
    let mut fh: FSHandleC = core::mem::zeroed();
    if FS_OpenFileHandle_Silent(path.as_ptr(), &mut fh, core::ptr::null_mut()) < 0 {
        return 0;
    }

    let mut header: DHeaderC = core::mem::zeroed();
    if FS_fread(
        (&mut header as *mut DHeaderC).cast::<c_void>(),
        1,
        core::mem::size_of::<DHeaderC>(),
        &mut fh,
    ) != core::mem::size_of::<DHeaderC>()
    {
        FS_fclose(&mut fh);
        return 0;
    }

    let version = little_long(header.version);
    if version != BSPVERSION && version != BSP2VERSION {
        FS_fclose(&mut fh);
        return 0;
    }

    let ofs = little_long(header.lumps[LUMP_ENTITIES].fileofs);
    let mut len = little_long(header.lumps[LUMP_ENTITIES].filelen);
    if ofs < 0 || len <= 0 {
        FS_fclose(&mut fh);
        return 0;
    }
    if len > 8192 - 1 {
        len = 8192 - 1;
    }

    if FS_fseek(&mut fh, ofs as c_long, SEEK_SET) != 0 {
        FS_fclose(&mut fh);
        return 0;
    }
    let got = FS_fread(buf.as_mut_ptr().cast::<c_void>(), 1, len as usize, &mut fh);
    FS_fclose(&mut fh);
    if got == 0 {
        return 0;
    }
    buf[got] = 0;

    let mut p = buf.as_ptr();
    while *p != 0 && *p != b'{' as c_char {
        p = p.add(1);
    }
    if *p == 0 {
        return 0;
    }
    p = p.add(1);

    loop {
        p = fs_map_title_quoted(p, key.as_mut_ptr(), 64);
        if p.is_null() {
            break;
        }
        p = fs_map_title_quoted(p, val.as_mut_ptr(), 256);
        if p.is_null() {
            break;
        }
        if q_strcasecmp(key.as_ptr(), c"message".as_ptr()) == 0 {
            q_strlcpy(out, val.as_ptr(), outsize);
            return if *out != 0 { 1 } else { 0 };
        }
    }

    0
}

/// `FS_RandMap_f` -- pick one of the installed maps and start it.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_RandMap_f() {
    let (prefix, pre_len) = cmd_prefix_arg();

    fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, pre_len);

    if LISTNAME_COUNT == 0 {
        CON_Printf(PRINT_NORMAL, c"No maps found.\n".as_ptr());
        return;
    }

    // rand() is never seeded anywhere in this engine, and the callers that
    // matter -- cl_tent.c's debris angles and everything downstream of the
    // gamecode's RNG -- are written against that determinism.  Seeding it from
    // a console command would change all of them; mix the clock in locally
    // instead, so two randmaps in one session differ and nothing else is
    // touched.
    let which = ((rand() as c_uint) + ((Sys_DoubleTime() * 1000.0) as c_uint))
        % (LISTNAME_COUNT as c_uint);

    CON_Printf(
        PRINT_NORMAL,
        c"Starting map %s...\n".as_ptr(),
        LISTNAMES[which as usize],
    );
    Cbuf_AddText(va(c"map %s\n".as_ptr(), LISTNAMES[which as usize]));

    FS_FreeNameList();
}

/// `FS_Skies_f` -- the skyboxes `sky` will accept.  gl_sky.c's suf[] and its
/// two search directories are restated because quakefs.c is renderer-
/// independent and is also compiled into the software client, which has no
/// gl_sky.c to extern them from.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_Skies_f() {
    static SKYFACES: [&[u8]; 6] = [b"rt\0", b"bk\0", b"lf\0", b"ft\0", b"up\0", b"dn\0"];
    static SKYEXTS: [&[u8]; 3] = [b".png\0", b".tga\0", b".pcx\0"];
    static SKYDIRS: [&[u8]; 2] = [b"gfx/env\0", b"skies\0"];

    let (prefix, pre_len) = cmd_prefix_arg();
    let mut suffix = [0 as c_char; 16];
    let mut reset: c_int = 1;

    for d in 0..2 {
        for f in 0..6 {
            for e in 0..3 {
                q_snprintf(
                    suffix.as_mut_ptr(),
                    16,
                    c"_%s%s".as_ptr(),
                    SKYFACES[f].as_ptr().cast::<c_char>(),
                    SKYEXTS[e].as_ptr().cast::<c_char>(),
                );
                fs_scan_files_ex(
                    SKYDIRS[d].as_ptr().cast::<c_char>(),
                    suffix.as_ptr(),
                    prefix,
                    pre_len,
                    reset,
                );
                reset = 0;
            }
        }
    }

    show_name_list(
        c"No skyboxes found.\n\n".as_ptr(),
        c"Found %d skyboxes:\n\n".as_ptr(),
    );
}

/// `FS_Games_f` -- the same scan ListGames does, rendered to the console
/// instead of into a completion buffer; fillMatches returns early on a NULL
/// buffer, which is what makes passing NULL here safe.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_Games_f() {
    let (prefix, _pre_len) = cmd_prefix_arg();

    ListGames(prefix, core::ptr::null_mut(), 0);
    show_name_list(
        c"No game directories found.\n\n".as_ptr(),
        c"Found %d game directories:\n\n".as_ptr(),
    );
}

/// `CheckRegistered` -- the pop.txt graphic has to be in the pak for the
/// registered features, and this verifies it byte for byte.
#[no_mangle]
pub unsafe extern "C" fn CheckRegistered() -> c_int {
    let mut check = [0u16; 128];
    let mut fh: FSHandleC = core::mem::zeroed();

    // Through the handle, not a raw FILE *: an install repacked as a .pk3
    // keeps pop.lmp in a deflated entry, and FS_OpenFile hands back a NULL
    // FILE * for those.  Reading it the old way silently demoted a registered
    // install to shareware.
    if FS_OpenFileHandle(c"gfx/pop.lmp".as_ptr(), &mut fh, core::ptr::null_mut()) < 0 {
        return -1;
    }

    if FS_fread(
        check.as_mut_ptr().cast::<c_void>(),
        1,
        core::mem::size_of_val(&check),
        &mut fh,
    ) != core::mem::size_of_val(&check)
    {
        FS_fclose(&mut fh);
        return -1;
    }
    FS_fclose(&mut fh);

    for i in 0..128 {
        if POP[i] != big_short(check[i]) {
            CON_Printf(PRINT_TERMONLY, c"Corrupted data file\n".as_ptr());
            return -1;
        }
    }

    0
}

/// Point the gamedir tracking back at data1, whose paths are the base ones.
unsafe fn fs_gamedir_data1() {
    qerr_strlcpy(
        c"Host_Game_f".as_ptr(),
        3471,
        (&raw mut fs_gamedir_nopath).cast::<c_char>(),
        c"data1".as_ptr(),
        MAX_QPATH,
    );
    FS_MakePath_BUF(
        MAKEPATH_BASEDIR,
        core::ptr::null_mut(),
        (&raw mut FS_GAMEDIR).cast::<c_char>(),
        MAX_OSPATH,
        c"data1".as_ptr(),
    );
    FS_MakePath_BUF(
        MAKEPATH_USERBASE,
        core::ptr::null_mut(),
        (&raw mut FS_USERDIR).cast::<c_char>(),
        MAX_OSPATH,
        c"data1".as_ptr(),
    );
}

/// The longest list `game` reports, and the most directories it takes.
const FS_GAMENAMES_LEN: usize = 1024;
const FS_GAME_MAXDIRS: usize = 16;

/// `FS_GameNames` -- what `game` reports, the way Ironwail's
/// COM_GetGameNames(true) does: data1, then every gamedir above it, bottom to
/// top, joined by ';' -- "data1;portals;mymod".  Read off the search path
/// rather than kept beside it, so -game at launch, the mission pack FS_Init
/// folds in and a runtime switch all report what is actually mounted.  Each
/// gamedir is one path_id (its basedir and userdir halves share it), and the
/// Quake PAK's path_id 0 is no gamedir.
#[export_name = "FS_GameNames"]
unsafe extern "C" fn fs_game_names(out: &mut [c_char; FS_GAMENAMES_LEN]) {
    let mut names: [*const c_char; 32] = [core::ptr::null(); 32];
    let mut ids = [0 as c_uint; 32];
    let mut n = 0usize;
    let mut search = FS_SEARCHPATHS;
    while !search.is_null() && n < 32 {
        let s = &*search;
        if s.pack.is_null() && s.zip.is_null() && s.path_id != 0 && !ids[..n].contains(&s.path_id) {
            // COM_SkipPath: what follows the last separator
            let full = s.filename.as_ptr();
            let mut base = full;
            let mut p = full;
            while *p != 0 {
                if *p == b'/' as c_char || *p == b'\\' as c_char {
                    base = p.add(1);
                }
                p = p.add(1);
            }
            ids[n] = s.path_id;
            names[n] = base;
            n += 1;
        }
        search = s.next;
    }
    out[0] = 0;
    while n > 0 {
        n -= 1;
        if out[0] != 0 {
            q_strlcat(out.as_mut_ptr(), c";".as_ptr(), FS_GAMENAMES_LEN);
        }
        q_strlcat(out.as_mut_ptr(), names[n], FS_GAMENAMES_LEN);
    }
}

/// `Host_Game_f` -- "game" prints what is mounted; "game <dir> [<dir>...]"
/// switches to it.  Ironwail's COM_Game_f/COM_SwitchGame, adapted to Hexen
/// II: a "-name" argument is a mission pack and is mounted first, so "game
/// mymod -portals" runs mymod over Portal of Praevus.  portals is the base
/// for whatever sits above it, so it goes first wherever it is named.  The
/// old "game <dir> 1" is kept: a number after the first argument is the
/// portals flag, and adds portals only under a mod, and only where it is
/// installed, as it always did.  #1272.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Host_Game_f() {
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut dirs = [[0 as c_char; MAX_QPATH]; FS_GAME_MAXDIRS];
    let mut names = [0 as c_char; FS_GAMENAMES_LEN];
    let mut current = [0 as c_char; FS_GAMENAMES_LEN];
    let mut ndirs = 0usize;
    let mut legacy_portals = false;
    let mut choice = [0 as c_char; 32];
    let argc = QuakeFS_TargetGameArgs(choice.as_mut_ptr(), choice.len());
    if argc == 0 {
        return;
    }

    fs_game_names(&mut current);
    if argc < 2 {
        CON_Printf(PRINT_NORMAL, c"\"game\" is \"%s\"\n".as_ptr(), current.as_ptr());
        return;
    }

    for pri in 0..2 {
        for i in 1..argc {
            let mut p = Cmd_Argv(i);
            let arg = CStr::from_ptr(p).to_bytes();
            if i > 1 && !arg.is_empty() && arg.iter().all(u8::is_ascii_digit) {
                if pri == 0 && atoi(p) != 0 {
                    legacy_portals = true;
                }
                continue;
            }
            if *p == 0 {
                p = c"data1".as_ptr();
            }
            if pri == 0 {
                if *p != b'-' as c_char {
                    continue;
                }
                p = p.add(1);
            } else if *p == b'-' as c_char {
                continue;
            }

            // ':' too: on Windows "C:foo" is a drive-relative path, which
            // FS_Gamedir already refuses at launch
            let name = CStr::from_ptr(p).to_bytes();
            if name.is_empty()
                || name == b"."
                || name.windows(2).any(|w| w == b"..")
                || name.iter().any(|&c| c == b'/' || c == b'\\' || c == b':')
                || name.len() >= MAX_QPATH
            {
                CON_Printf(
                    PRINT_NORMAL,
                    c"gamedir should be a single directory name, not a path\n".as_ptr(),
                );
                return;
            }
            if q_strcasecmp(p, c"data1".as_ptr()) == 0 {
                continue; // always there, below everything
            }
            if dirs[..ndirs].iter().any(|d| q_strcasecmp(d.as_ptr(), p) == 0) {
                continue;
            }
            if ndirs == FS_GAME_MAXDIRS {
                CON_Printf(PRINT_NORMAL, c"too many game directories\n".as_ptr());
                return;
            }
            q_strlcpy(dirs[ndirs].as_mut_ptr(), p, MAX_QPATH);
            ndirs += 1;
        }
    }

    let mut portals_at = dirs[..ndirs]
        .iter()
        .position(|d| q_strcasecmp(d.as_ptr(), c"portals".as_ptr()) == 0);
    if portals_at.is_some() && FS_ProbeCampaigns(core::ptr::null_mut()) == 0 {
        CON_Printf(PRINT_NORMAL, c"Portal of Praevus data not found\n".as_ptr());
        return;
    }
    if portals_at.is_none() && legacy_portals && ndirs > 0 && ndirs < FS_GAME_MAXDIRS
        && FS_ProbeCampaigns(core::ptr::null_mut()) != 0
    {
        portals_at = Some(ndirs);
        ndirs += 1;
    }
    if let Some(j) = portals_at {
        dirs[..=j].rotate_right(1);
        q_strlcpy(dirs[0].as_mut_ptr(), c"portals".as_ptr(), MAX_QPATH);
    }

    q_strlcpy(names.as_mut_ptr(), c"data1".as_ptr(), FS_GAMENAMES_LEN);
    for d in &dirs[..ndirs] {
        q_strlcat(names.as_mut_ptr(), c";".as_ptr(), FS_GAMENAMES_LEN);
        q_strlcat(names.as_mut_ptr(), d.as_ptr(), FS_GAMENAMES_LEN);
    }

    // The top of the list: the gamedir, and the one a Quake mode is named by.
    let mut dir = if ndirs > 0 {
        dirs[ndirs - 1].as_ptr()
    } else {
        c"data1".as_ptr()
    };

    // already the current game?  A Quake mode's gamedir counts only with its
    // PAK mounted from where quake_path points now: `-game quake-cross`
    // starts with none, and a changed quake_path must take effect (#1176).
    if q_strcasecmp(names.as_ptr(), current.as_ptr()) == 0
        && fs_quake_mount_current(dir)
    {
        CON_Printf(
            PRINT_NORMAL,
            c"\"game\" is already \"%s\"\n".as_ptr(),
            current.as_ptr(),
        );
        if choice[0] != 0 {
            Cbuf_AddText(choice.as_ptr());
        }
        return;
    }

    // FS_Init's -game gate, at runtime too: only the full game runs modified
    // content.  hwsv is exempt, as it is from the startup check.  #171.
    if QuakeFS_TargetIsH2W() == 0
        && ndirs > 0
        && (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) == 0
    {
        CON_Printf(
            PRINT_NORMAL,
            c"You must have the full version of Hexen II to play modified games\n".as_ptr(),
        );
        return;
    }

    // A Quake mode's gamedir (#1176) runs alone: it is a whole game with its
    // own PAK, saves and config.cfg, not a layer over another one.
    let qmode = FS_QuakeModeForGame(dir);
    if ndirs > 1 {
        if let Some(d) = dirs[..ndirs]
            .iter()
            .find(|d| FS_QuakeModeForGame(d.as_ptr()) != FS_QUAKE_NONE)
        {
            CON_Printf(
                PRINT_NORMAL,
                c"\"%s\" is a Quake mode and runs on its own\n".as_ptr(),
                d.as_ptr(),
            );
            return;
        }
    }

    // A Quake mode's gamedir needs its Quake PAK, loaded here, before
    // anything is torn down, so a missing or wrong PAK refuses the switch and
    // leaves the running game alone.  Its directory under the userdir holds
    // that mode's saves and config.cfg and is created on first use; the
    // rerelease's is under .rerelease, made by fs_quake_flavor_userdir.
    let mut qpaks = QuakePaks::none();
    let mut qpath = [0 as c_char; MAX_OSPATH];
    if qmode != FS_QUAKE_NONE {
        qpaks = fs_quake_open(Cvar_VariableString(c"quake_path".as_ptr()), qmode, &mut qpath);
        if qpaks.count == 0 {
            return;
        }
        if fs_quake_flavor_subdir(qmode, fs_quake_set_rerelease(&qpaks)).is_none() {
            q_snprintf(
                path.as_mut_ptr(),
                MAX_OSPATH,
                c"%s/%s".as_ptr(),
                (*host_parms).userdir,
                dir,
            );
            Sys_mkdir(path.as_ptr(), 0);
        }
    }
    // validate that every directory exists (data1 is never in the list)
    else {
        for d in &dirs[..ndirs] {
            dir = d.as_ptr();
            // fs_basedir, not host_parms->basedir: -basedir moves the former
            // and never touches the latter (uhexen2-5mhd).
            q_snprintf(
                path.as_mut_ptr(),
                MAX_OSPATH,
                c"%s/%s".as_ptr(),
                fs_basedir_ptr(),
                dir,
            );
            if Sys_FileType(path.as_ptr()) != FS_ENT_DIRECTORY {
                // ...or under the userdir: FS_AddGameDirectory mounts both and
                // requires neither to exist, so a mod installed only under
                // ~/.hexen2/<dir> loads perfectly well (uhexen2-3m0h).
                q_snprintf(
                    path.as_mut_ptr(),
                    MAX_OSPATH,
                    c"%s/%s".as_ptr(),
                    (*host_parms).userdir,
                    dir,
                );
                if Sys_FileType(path.as_ptr()) != FS_ENT_DIRECTORY {
                    CON_Printf(
                        PRINT_NORMAL,
                        c"Game directory \"%s\" not found\n".as_ptr(),
                        dir,
                    );
                    return;
                }
            }
            // Quake's own data is not a Hexen II mod: mounted as one, its
            // gfx.wad replaces Hexen II's (#1238).  It is what quake_path is for.
            if FS_IsQuakeData(fs_basedir_ptr(), dir) != 0
                || FS_IsQuakeData((*host_parms).userdir, dir) != 0
            {
                CON_Printf(
                    PRINT_NORMAL,
                    c"\"%s\" holds Quake's data, not a Hexen II mod: %s\n".as_ptr(),
                    dir,
                    QuakeFS_TargetQuakeDataHint(),
                );
                return;
            }
        }
    }

    // === FULL ENGINE RESET ===

    // save config to the old mod's directory, stop everything, flush the
    // memory, and drop the stale client state
    if crate::vm_callback::invoke(QuakeFS_TargetClientReset).is_err() {
        return;
    }
    QuakeFS_TargetClientClearState();

    // discard any pending commands from the old mod
    Cbuf_Clear();

    // Reset the filesystem back to the base game before adding new game
    // paths.  Unwind to fs_base_nomp_searchpaths, NOT fs_base_searchpaths:
    // the latter includes portals whenever the session was launched with
    // -game, and stopping there left pak3 on the path across every later
    // switch (uhexen2-5vb6).
    fs_unwind_searchpaths(FS_BASE_NOMP_SEARCHPATHS, 0);
    FS_BASE_SEARCHPATHS = FS_BASE_NOMP_SEARCHPATHS;

    // The unwind above just took pak3/pak4 off the searchpath, so drop the
    // flag that says they are on it.  gameflags is accumulate-only except for
    // this one bit, and left stale it is fatal rather than cosmetic:
    // CL_ParseServerInfo calls CL_LoadInfoStrings whenever it is set, and that
    // Host_Errors on a missing infolist.txt in the middle of a map load
    // (uhexen2-lx4m).  It is re-set below when portals is genuinely re-added.
    gameflags &= !GAME_PORTALS;

    Cache_Flush();

    // The Quake PAK follows the game: a Quake mode's gamedir mounts its own,
    // anything else gets the command line's back (usually none).  After the
    // reset above, so nothing still holds a model or sound from it.
    if qmode != FS_QUAKE_NONE {
        fs_quake_install(&qpaks, qmode, qpath.as_ptr());
    } else {
        fs_quake_restore_startup();
    }

    // mount them bottom to top.  portals under a mod is the base the mod
    // reads, so the base mark moves above it; portals alone does not.
    for (j, d) in dirs[..ndirs].iter().enumerate() {
        dir = d.as_ptr();
        let base_fs = if q_strcasecmp(dir, c"portals".as_ptr()) == 0 {
            1
        } else {
            0
        };
        fs_add_game_directory(dir, base_fs);
        if base_fs != 0 && j + 1 < ndirs {
            FS_BASE_SEARCHPATHS = FS_SEARCHPATHS;
        }
    }
    if ndirs == 0 {
        fs_gamedir_data1();
    }

    // A game the client cannot run -- a gfx.wad without a lump it fetches by
    // name would be a Sys_Error in Draw_ReInit -- falls back to data1, with
    // a message, before anything loads from it (#1238).
    if ndirs > 0 {
        let why = QuakeFS_TargetGameUnusable();
        if !why.is_null() {
            CON_Printf(
                PRINT_NORMAL,
                c"Can't switch to \"%s\": %s.  Back to data1.\n".as_ptr(),
                names.as_ptr(),
                why,
            );
            fs_unwind_searchpaths(FS_BASE_NOMP_SEARCHPATHS, 0);
            FS_BASE_SEARCHPATHS = FS_BASE_NOMP_SEARCHPATHS;
            gameflags &= !GAME_PORTALS;
            fs_quake_restore_startup();
            fs_gamedir_data1();
            choice[0] = 0;
        }
    }

    // One mod's edict limit does not carry into the next (Ironwail's
    // COM_SwitchGame).  By name: the cvar is the server's (sv_main.c).
    let edicts = Cvar_FindVar(c"max_edicts".as_ptr());
    if !edicts.is_null() && !(*edicts).default_string.is_null() {
        Cvar_SetQuick(edicts, (*edicts).default_string);
    }

    // Reload the client's view of the new mod and hold the video mode across
    // the config exec that follows
    if crate::vm_callback::invoke(QuakeFS_TargetClientReinit).is_err() {
        return;
    }
    QuakeFS_TargetVidLock();
    Cbuf_AddText(c"unbindall\nunaliasall\n".as_ptr());
    Cbuf_AddText(QuakeFS_TargetStartupScript());
    Cbuf_AddText(c"vid_unlock\n".as_ptr());
    if choice[0] != 0 {
        Cbuf_AddText(choice.as_ptr());
    }
    fs_game_names(&mut names);
    CON_Printf(PRINT_NORMAL, c"\n\"game\" changed to \"%s\"\n".as_ptr(), names.as_ptr());
}

//============================================================================
// Quake modes (#1176)
//============================================================================
// A Quake PAK is mounted at the tail of the search path, below data1, with
// path_id 0, which is how the server, the model loader and the palette code
// tell its files from Hexen II's.  What it exposes depends on the mode (see
// fs_load_pack_file).  -quakemaps/-quakeprogs/-quakecross pick a mode for the
// whole session; the Mods menu's Quake heading picks one at runtime by
// switching to that mode's gamedir, and Host_Game_f mounts the PAK to match.
// Every mode keeps its own gamedir so saves and config.cfg never mix.
//
// A mode mounts pak0 and every pakN after it in the same folder, as
// Ironwail's COM_AddGameDirectory does (#1185): a registered install's PAK1
// brings episodes 2 to 4, `end` and the registered-only monsters.  Each is a
// path_id 0 entry, the later ones searched first, so a later PAK overrides an
// earlier one.

/// `FS_QUAKE_*` in quakefs.h.
const FS_QUAKE_NONE: c_int = 0;
/// Maps, palette, FS_QUAKE_MAPS_SOUNDS and FS_QUAKE_MAPS_MODELS only:
/// Hexen II gamecode on Quake maps (#1175, #1247, #1275).
const FS_QUAKE_MAPS: c_int = 1;
/// Quake's own gamecode, models and sounds on its maps (#997).
const FS_QUAKE_PROGS: c_int = 2;
/// The only Quake sounds the maps mode mounts: a key door's unlock and
/// try sounds, the beep of a fixture's message (#1255), which the
/// maintainer decided are Quake's own there too (#1247), the hum of
/// Chthon's electrodes, which follow Quake's (#1195), and what Quake's
/// two bosses play, which the maintainer decided stay Quake's own there
/// (#1275).  pr_edict.c ED_QuakeKeySound, ED_QuakeTrySound,
/// ED_QuakeTalkSound, ED_QuakeLightningUse and the boss code play them
/// under the quake: name, so the client reads them from this PAK alone
/// (snd_mem.c S_LoadQuakeSound); the lava ball's r_exp3.wav is played by
/// the client for the explosion Quake's code raised (quake_tent.h).
/// Hexen II ships none of these names but weapons/r_exp3.wav, which stays
/// its own: its PAKs are mounted above this one.  HexenWorld's hw/ has its
/// own misc/talk.wav, mounted above this PAK.
const FS_QUAKE_MAPS_SOUNDS: [&[u8]; 17] = [
    b"sound/doors/meduse.wav",
    b"sound/doors/runeuse.wav",
    b"sound/doors/baseuse.wav",
    b"sound/doors/medtry.wav",
    b"sound/doors/runetry.wav",
    b"sound/doors/basetry.wav",
    b"sound/misc/talk.wav",
    b"sound/misc/power.wav",
    // Chthon, boss.qc
    b"sound/boss1/out1.wav",
    b"sound/boss1/sight1.wav",
    b"sound/boss1/throw.wav",
    b"sound/boss1/pain.wav",
    b"sound/boss1/death.wav",
    b"sound/weapons/r_exp3.wav",
    // Shub-Niggurath, oldone.qc (registered PAK1)
    b"sound/boss2/death.wav",
    b"sound/boss2/pop2.wav",
    b"sound/misc/r_tele1.wav",
];
/// The only Quake models the maps mode mounts, Quake's bosses' (#1275):
/// Chthon, his lava ball and its explosion, Shub-Niggurath and the gibs of
/// her end.  Mounted as quake/<name>, a private name like the status bar's
/// art, so they can never stand in for a Hexen II file, nor a mod's file
/// stand in for them by its Quake name.  pr_edict.c QM_BOSS_MDL and its
/// neighbours precache them under these names.
const FS_QUAKE_MAPS_MODELS: [&[u8]; 7] = [
    b"progs/boss.mdl",
    b"progs/lavaball.mdl",
    b"progs/s_explod.spr",
    b"progs/oldone.mdl",
    b"progs/gib1.mdl",
    b"progs/gib2.mdl",
    b"progs/gib3.mdl",
];
/// Hexen II classes against Quake's monsters (#998).
const FS_QUAKE_CROSS: c_int = 3;
/// The Quake player against Hexen II's monsters on Hexen II maps (#1174).
const FS_QUAKE_PLAYER: c_int = 4;

/// The gamedir each mode plays in.  None of these is the `quake` directory a
/// Hexen II mod already uses ("Quake Sounds & Weapons").
const FS_QUAKE_GAMES: [(&CStr, c_int); 4] = [
    (c"quake-pure", FS_QUAKE_PROGS),
    (c"quake-cross", FS_QUAKE_CROSS),
    (c"quake-maps", FS_QUAKE_MAPS),
    (c"quake-player", FS_QUAKE_PLAYER),
];

static mut FS_QUAKE_MODE: c_int = FS_QUAKE_NONE;
static mut FS_QUAKE_GEN: c_uint = 0;
static mut FS_QUAKE_PAK: [c_char; MAX_OSPATH] = [0; MAX_OSPATH];
static mut FS_QUAKE_STARTUP_MODE: c_int = FS_QUAKE_NONE;
static mut FS_QUAKE_STARTUP_PAK: *const c_char = core::ptr::null();
static mut FS_QUAKE_REGISTERED: bool = false;
/// The mounted Quake PAKs are the 2021 rerelease's (its pak0 holds E2M1).
static mut FS_QUAKE_RERELEASE: bool = false;

/// Where a Quake mode played on the 2021 rerelease keeps its saves,
/// config.cfg, demos and screenshots: `<userdir>/.rerelease/<mode>`.
/// Ironwail keeps the two flavours in separate settings folders
/// (sys_sdl_unix.c Sys_GetAltUserPrefDir, `.original` and `.rerelease`);
/// here the original keeps `<userdir>/<mode>`, which every mode had before
/// the rerelease ran (#1291), so nothing has to move.  The leading dot keeps
/// the folder out of every Sys_ListDirectories, so out of the Mods menu.
const FS_QUAKE_RERELEASE_DIR: &CStr = c".rerelease";

/// The userdir subfolder a gamedir's userdir half lives under, or None for
/// `<userdir>/<dir>` itself: the rerelease's folder for a Quake mode's
/// gamedir with the rerelease mounted.  Pure, so test_quake_flavor.py
/// compiles it.
fn fs_quake_flavor_subdir(mode: c_int, rerelease: bool) -> Option<&'static CStr> {
    if mode != FS_QUAKE_NONE && rerelease {
        Some(FS_QUAKE_RERELEASE_DIR)
    } else {
        None
    }
}

/// fs_add_game_directory's half of fs_quake_flavor_subdir: point FS_USERDIR
/// at `<userdir>/.rerelease/<dir>` and create it.  Where the gamedir itself
/// was the original's folder (Windows and the browser keep the userdir in
/// the Hexen II folder), it moves too, so the original's saves and
/// config.cfg are not on the search path at all.
unsafe fn fs_quake_flavor_userdir(dir: *const c_char) {
    let Some(sub) = fs_quake_flavor_subdir(FS_QuakeModeForGame(dir), FS_QUAKE_RERELEASE) else {
        return;
    };
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut err: c_int = 0;
    FS_MakePath_BUF(MAKEPATH_USERBASE, &mut err, path.as_mut_ptr(), MAX_OSPATH, sub.as_ptr());
    if err != 0 {
        return;
    }
    Sys_mkdir(path.as_ptr(), 0);
    let n = strlen(path.as_ptr());
    if q_snprintf(path.as_mut_ptr().add(n), MAX_OSPATH - n, c"/%s".as_ptr(), dir) as usize >= MAX_OSPATH - n {
        return;
    }
    Sys_mkdir(path.as_ptr(), 0);
    if strcmp((&raw const FS_GAMEDIR).cast::<c_char>(), (&raw const FS_USERDIR).cast::<c_char>()) == 0 {
        q_strlcpy((&raw mut FS_GAMEDIR).cast::<c_char>(), path.as_ptr(), MAX_OSPATH);
    }
    q_strlcpy((&raw mut FS_USERDIR).cast::<c_char>(), path.as_ptr(), MAX_OSPATH);
}

/// pak0 of `set` holds E2M1, which only the 2021 rerelease's does.
unsafe fn fs_quake_set_rerelease(set: &QuakePaks) -> bool {
    set.count > 0 && fs_quake_pack_has(set.pak[0], c"maps/e2m1.bsp")
}

/// The most PAKs one mount takes, pak0 included.  Ironwail has no limit; with
/// no allocator the set is a fixed array, and id shipped two.
const FS_QUAKE_MAX_PAKS: usize = 16;

/// The PAKs one Quake mount is made of, pak0 first, loaded but on no search
/// path until fs_quake_install puts them there.
struct QuakePaks {
    pak: [*mut PackC; FS_QUAKE_MAX_PAKS],
    count: usize,
}

impl QuakePaks {
    const fn none() -> Self {
        QuakePaks { pak: [core::ptr::null_mut(); FS_QUAKE_MAX_PAKS], count: 0 }
    }
}

/// `FS_QuakeMode` -- what the mounted Quake PAK is for, FS_QUAKE_NONE when
/// none is.  Read by the server instead of the command line, so the mode can
/// change at runtime.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeMode() -> c_int {
    FS_QUAKE_MODE
}

/// `FS_QuakeRegistered` -- whether the mounted Quake PAKs are registered
/// Quake, by fs_quake_registered (Ironwail's COM_CheckRegistered test); false
/// when none is mounted.  What Quake's gamecode should read as `registered`.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeRegistered() -> c_int {
    FS_QUAKE_REGISTERED as c_int
}

/// `FS_QuakePak` -- the pak0 the mounted Quake PAKs came from, "" when none
/// is mounted.  localization.c reads QuakeEX.kpf from beside its id1 (#1291).
#[no_mangle]
pub unsafe extern "C" fn FS_QuakePak() -> *const c_char {
    (&raw const FS_QUAKE_PAK).cast::<c_char>()
}

/// `FS_QuakeGeneration` -- bumped on every mount and unmount, so code that
/// caches something read from the PAK (the Quake palette) knows to reread it.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeGeneration() -> c_uint {
    FS_QUAKE_GEN
}

/// `FS_QuakeModeForGame` -- the mode a gamedir name selects, FS_QUAKE_NONE
/// for every other directory.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeModeForGame(dir: *const c_char) -> c_int {
    if dir.is_null() {
        return FS_QUAKE_NONE;
    }
    for (name, mode) in FS_QUAKE_GAMES {
        if q_strcasecmp(dir, name.as_ptr()) == 0 {
            return mode;
        }
    }
    FS_QUAKE_NONE
}

/// The gamedir a mode plays in, from FS_QUAKE_GAMES.
fn fs_quake_game_for_mode(mode: c_int) -> &'static CStr {
    for (name, m) in FS_QUAKE_GAMES {
        if m == mode {
            return name;
        }
    }
    c"data1"
}

/// Resolve the `quake_path` setting to a PAK file: the file itself, or
/// PAK0.PAK inside it or inside its id1, in either case (quakestore's
/// find_pak0).  False when the setting is empty or names nothing usable.
unsafe fn fs_quake_find(setting: *const c_char, out: &mut [c_char; MAX_OSPATH]) -> bool {
    if setting.is_null() || *setting == 0 {
        return false;
    }
    match Sys_FileType(setting) {
        FS_ENT_FILE => {
            q_strlcpy(out.as_mut_ptr(), setting, MAX_OSPATH);
            true
        }
        FS_ENT_DIRECTORY => quakestore::find_pak0(setting, out),
        _ => false,
    }
}

/// How `quake_path` is read: unset looks for the basedir's own id1, a
/// relative path is under the basedir, an absolute one is taken as is, so a
/// copied Hexen II folder with Quake's id1 in it keeps working.  A drive
/// letter or a leading slash of either kind is absolute on every platform.
/// Pure, so test_quake_modes.py compiles it on its own.
const FS_QUAKE_PATH_UNSET: i32 = 0;
const FS_QUAKE_PATH_RELATIVE: i32 = 1;
const FS_QUAKE_PATH_ABSOLUTE: i32 = 2;
fn fs_quake_path_kind(setting: &[u8]) -> i32 {
    match setting {
        [] => FS_QUAKE_PATH_UNSET,
        [b'/' | b'\\', ..] => FS_QUAKE_PATH_ABSOLUTE,
        [drive, b':', ..] if drive.is_ascii_alphabetic() => FS_QUAKE_PATH_ABSOLUTE,
        _ => FS_QUAKE_PATH_RELATIVE,
    }
}

/// The most places an unset `quake_path` is looked for.
const FS_QUAKE_MAX_DEFAULTS: usize = quakestore::MAX_CANDIDATES;

/// Which places an unset `quake_path` searches.  Ironwail's switches
/// (common.c COM_InitBaseDir): -steam, -gog and -epic (or -egs) search only
/// the stores named, not even the Hexen II folder; -nosteam, -nogog and
/// -noegs (or -noepic) leave one out.
unsafe fn fs_quake_search() -> u32 {
    let mut only = 0;
    if COM_CheckParm(c"-steam".as_ptr()) != 0 {
        only |= quakestore::SEARCH_STEAM;
    }
    if COM_CheckParm(c"-gog".as_ptr()) != 0 {
        only |= quakestore::SEARCH_GOG;
    }
    if COM_CheckParm(c"-epic".as_ptr()) != 0 || COM_CheckParm(c"-egs".as_ptr()) != 0 {
        only |= quakestore::SEARCH_EPIC;
    }
    let mut search = if only != 0 { only } else { quakestore::SEARCH_ALL };
    if COM_CheckParm(c"-nosteam".as_ptr()) != 0 {
        search &= !quakestore::SEARCH_STEAM;
    }
    if COM_CheckParm(c"-nogog".as_ptr()) != 0 {
        search &= !quakestore::SEARCH_GOG;
    }
    if COM_CheckParm(c"-noegs".as_ptr()) != 0 || COM_CheckParm(c"-noepic".as_ptr()) != 0 {
        search &= !quakestore::SEARCH_EPIC;
    }
    search
}

/// Where Quake may be when `quake_path` is unset, in order: its id1 beside
/// data1 in the Hexen II folder, then a Steam, GOG or Epic install (#1186).
/// Each is a directory fs_quake_find's search runs in.
unsafe fn fs_quake_default_dirs(dirs: &mut [quakestore::Candidate; FS_QUAKE_MAX_DEFAULTS]) -> usize {
    quakestore::candidates(FS_GetBasedir(), &quakestore::os_roots(), fs_quake_search(), dirs)
}

/// Which Quake an unset `quake_path` takes when it finds both the original
/// and the 2021 rerelease, `quakestore::FLAVOR_*`.  Ironwail's switches
/// first (common.c COM_InitBaseDir: -prefremaster, -remaster or -remastered,
/// then -preforiginal or -original), and `fixed` says one decided; then
/// the `quake_flavor` cvar the Quake modes menu keeps in quakepath.cfg.  The
/// dedicated servers have no such cvar, so only the switches choose there.
unsafe fn fs_quake_flavor(fixed: &mut bool) -> c_int {
    *fixed = true;
    for flag in [c"-prefremaster", c"-remaster", c"-remastered"] {
        if COM_CheckParm(flag.as_ptr()) != 0 {
            return quakestore::FLAVOR_REMASTERED;
        }
    }
    for flag in [c"-preforiginal", c"-original"] {
        if COM_CheckParm(flag.as_ptr()) != 0 {
            return quakestore::FLAVOR_ORIGINAL;
        }
    }
    *fixed = false;
    fs_quake_flavor_value(CStr::from_ptr(Cvar_VariableString(c"quake_flavor".as_ptr())).to_bytes())
}

/// A `quake_flavor` value, `quakestore::FLAVOR_*`: Ironwail's button
/// labels, in any case; anything else has not been asked.  Pure, so
/// test_quake_flavor.py compiles it.
fn fs_quake_flavor_value(value: &[u8]) -> c_int {
    if value.eq_ignore_ascii_case(b"remastered") {
        quakestore::FLAVOR_REMASTERED
    } else if value.eq_ignore_ascii_case(b"original") {
        quakestore::FLAVOR_ORIGINAL
    } else {
        quakestore::FLAVOR_ASK
    }
}

/// Where the last fs_quake_locate found its PAK, `quakestore::FROM_*`.
static mut FS_QUAKE_FROM: c_int = quakestore::FROM_NONE;
/// The same for the last FS_QuakeProbe, for the menu (FS_QuakeFoundFrom).
static mut FS_QUAKE_PROBE_FROM: c_int = quakestore::FROM_NONE;
/// Which flavours the last fs_quake_locate's store search saw,
/// `quakestore::FOUND_*`; 0 when quake_path was set.
static mut FS_QUAKE_FOUND: u32 = 0;
/// The same for the last FS_QuakeProbe, for the menu (FS_QuakeFlavors).
static mut FS_QUAKE_PROBE_FOUND: u32 = 0;

/// `quake_path` to a PAK file, by fs_quake_path_kind's rules.  An unset one
/// takes the first default whose PAK0.PAK is Quake's, of the flavour
/// fs_quake_flavor names when both are found, or failing that the first
/// PAK0.PAK at all, so the caller can say it is not Quake's.
unsafe fn fs_quake_locate(setting: *const c_char, out: &mut [c_char; MAX_OSPATH]) -> bool {
    let bytes: &[u8] = if setting.is_null() {
        &[]
    } else {
        CStr::from_ptr(setting).to_bytes()
    };
    FS_QUAKE_FROM = quakestore::FROM_NONE;
    FS_QUAKE_FOUND = 0;
    let found = match fs_quake_path_kind(bytes) {
        FS_QUAKE_PATH_UNSET => {
            let mut dirs = [quakestore::NO_CANDIDATE; FS_QUAKE_MAX_DEFAULTS];
            let count = fs_quake_default_dirs(&mut dirs);
            let mut fixed = false;
            let flavor = fs_quake_flavor(&mut fixed);
            let mut seen = 0;
            FS_QUAKE_FROM = quakestore::pick(&dirs[..count], flavor, out, &mut seen);
            FS_QUAKE_FOUND = seen;
            return FS_QUAKE_FROM != quakestore::FROM_NONE;
        }
        FS_QUAKE_PATH_RELATIVE => {
            let mut dir = [0 as c_char; MAX_OSPATH];
            let n = q_snprintf(
                dir.as_mut_ptr(),
                MAX_OSPATH,
                c"%s/%s".as_ptr(),
                FS_GetBasedir(),
                setting,
            );
            (n as usize) < MAX_OSPATH && fs_quake_find(dir.as_ptr(), out)
        }
        _ => fs_quake_find(setting, out),
    };
    if found {
        FS_QUAKE_FROM = quakestore::FROM_PATH;
    }
    found
}

/// Does a pak loaded for a Quake mode hold `name` (already renamed)?
unsafe fn fs_quake_pack_has(pak: *const PackC, name: &CStr) -> bool {
    for i in 0..(*pak).numfiles as usize {
        if strcmp((*(*pak).files.add(i)).name.as_ptr(), name.as_ptr()) == 0 {
            return true;
        }
    }
    false
}

/// Free a pack that is on no search path.
unsafe fn fs_free_pack(pak: *mut PackC) {
    fclose((*pak).handle);
    free((*pak).files.cast::<c_void>());
    Hash_Free(&mut (*pak).hash);
    Z_Free(pak.cast::<c_void>());
}

unsafe fn fs_free_zip(zip: *mut ZipPackC) {
    mz_zip_reader_end(&mut (*zip).archive);
    fclose((*zip).handle);
    free((*zip).files.cast::<c_void>());
    Hash_Free(&mut (*zip).hash);
    Z_Free(zip.cast::<c_void>());
}

/// Free a set that never reached the search path.
unsafe fn fs_quake_free_paks(set: &mut QuakePaks) {
    for pak in &set.pak[..set.count] {
        fs_free_pack(*pak);
    }
    set.count = 0;
}

/// `pak<n>.pak`, or `PAK<n>.PAK` when `upper`, into `out`; the length.
/// Pure, so test_quake_modes.py compiles it.
fn fs_quake_pak_name(n: usize, upper: bool, out: &mut [u8; 16]) -> usize {
    let (stem, ext) = if upper { (b"PAK", b".PAK") } else { (b"pak", b".pak") };
    let mut digits = [0u8; 8];
    let mut len = 0;
    let mut v = n;
    loop {
        digits[len] = b'0' + (v % 10) as u8;
        len += 1;
        v /= 10;
        if v == 0 {
            break;
        }
    }
    out[..3].copy_from_slice(stem);
    for i in 0..len {
        out[3 + i] = digits[len - 1 - i];
    }
    out[3 + len..7 + len].copy_from_slice(ext);
    7 + len
}

/// What fs_quake_scan's `open` found under one name.
#[derive(Clone, Copy, PartialEq)]
enum QuakeScan {
    /// No file by that name.
    Missing,
    /// Loaded, and now in the set.
    Mounted,
    /// A file, but unusable (bad header, or nothing this mode reads); skipped.
    Unusable,
}

/// The PAKs after pak0, by Ironwail's COM_AddGameDirectory rule: pak1, pak2,
/// ... until one is missing.  Each index is tried in lower case, then upper,
/// so an install copied off a CD (`PAK1.PAK`) works on a case-sensitive
/// filesystem.  Ironwail also stops at a PAK that fails to load; here one is
/// skipped instead, because a mode's filter (fs_load_pack_file) can leave a
/// sound-only PAK with nothing to serve, and that must not hide the next.
/// Returns the first index not tried.  Pure over `open`, so
/// test_quake_modes.py compiles it against a real directory.
fn fs_quake_scan(max: usize, mut open: impl FnMut(&[u8]) -> QuakeScan) -> usize {
    let mut n = 1;
    while n < max {
        let mut name = [0u8; 16];
        let mut found = false;
        for upper in [false, true] {
            let len = fs_quake_pak_name(n, upper, &mut name);
            if open(&name[..len]) != QuakeScan::Missing {
                found = true;
                break;
            }
        }
        if !found {
            break;
        }
        n += 1;
    }
    n
}

/// The folder `path` names a pak0.pak in, as a length to cut it at (the
/// slash included), or None when the file is named anything else: a PAK the
/// player picked by its own name is mounted alone.  Pure, for the test.
fn fs_quake_pak0_dir(path: &[u8]) -> Option<usize> {
    let cut = path.iter().rposition(|&c| c == b'/' || c == b'\\').map_or(0, |i| i + 1);
    if path[cut..].eq_ignore_ascii_case(b"pak0.pak") {
        Some(cut)
    } else {
        None
    }
}

/// Load the PAKs after the pak0 at `path` into `set`, for `mode`.
unsafe fn fs_quake_add_siblings(set: &mut QuakePaks, path: *const c_char, mode: c_int) {
    let bytes = CStr::from_ptr(path).to_bytes();
    let Some(cut) = fs_quake_pak0_dir(bytes) else {
        return;
    };
    let mut file = [0 as c_char; MAX_OSPATH];
    let stop = fs_quake_scan(FS_QUAKE_MAX_PAKS, |name| {
        if cut + name.len() >= MAX_OSPATH {
            return QuakeScan::Missing;
        }
        let dst = core::slice::from_raw_parts_mut(file.as_mut_ptr().cast::<u8>(), MAX_OSPATH);
        dst[..cut].copy_from_slice(&bytes[..cut]);
        dst[cut..cut + name.len()].copy_from_slice(name);
        dst[cut + name.len()] = 0;
        if Sys_FileType(file.as_ptr()) != FS_ENT_FILE {
            return QuakeScan::Missing;
        }
        let pak = fs_load_pack_file(file.as_ptr(), 0, 0, mode, None);
        if pak.is_null() {
            return QuakeScan::Unusable;
        }
        set.pak[set.count] = pak;
        set.count += 1;
        QuakeScan::Mounted
    });
    if stop == FS_QUAKE_MAX_PAKS {
        CON_Printf(
            PRINT_NORMAL,
            c"Quake modes read pak0 to pak%d; any later PAK is not mounted\n".as_ptr(),
            (FS_QUAKE_MAX_PAKS - 1) as c_int,
        );
    }
}

/// pak0 at `path`, then its siblings: what -quakemaps and quake_path mount.
/// Empty when pak0 itself does not load.
unsafe fn fs_quake_load_paks(path: *const c_char, mode: c_int) -> QuakePaks {
    let mut set = QuakePaks::none();
    let pak0 = fs_load_pack_file(path, 0, 0, mode, None);
    if !pak0.is_null() {
        set.pak[0] = pak0;
        set.count = 1;
        fs_quake_add_siblings(&mut set, path, mode);
    }
    set
}

/// Registered Quake, as Ironwail's COM_CheckRegistered decides it: id's
/// gfx/pop.lmp, byte for byte, in a PAK of the set (registered PAK1 has it,
/// shareware PAK0 does not).  The mode filter keeps it as quake/gfx/pop.lmp,
/// so Hexen II's own CheckRegistered never sees it.
unsafe fn fs_quake_registered(set: &QuakePaks) -> bool {
    set.pak[..set.count].iter().any(|&pak| {
        let mut check = [0u16; 128];
        for i in 0..(*pak).numfiles as usize {
            let file = (*pak).files.add(i);
            if strcmp((*file).name.as_ptr(), c"quake/gfx/pop.lmp".as_ptr()) != 0 {
                continue;
            }
            return (*file).filelen as usize >= core::mem::size_of_val(&check)
                && fseek((*pak).handle, (*file).filepos as c_long, SEEK_SET) == 0
                && fread(
                    check.as_mut_ptr().cast::<c_void>(),
                    1,
                    core::mem::size_of_val(&check),
                    (*pak).handle,
                ) == core::mem::size_of_val(&check)
                && (0..128).all(|i| POP[i] == big_short(check[i]));
        }
        false
    })
}

/// The modes that run on the 2021 rerelease's id1 (#1191): all four.  Quake
/// maps runs Hexen II's gamecode on the rerelease's maps.  The other three
/// run its progs.dat, whose `$' text, builtins and quad and pent lights the
/// Quake VM has had since #1291.  A mode added later is refused until it is
/// named here.  Pure, so test_quake_rerelease.py compiles it.
fn fs_quake_rerelease_supports(mode: c_int) -> bool {
    matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)
}

/// `FS_QuakeRereleaseSupports` -- whether `mode` runs on the 2021
/// rerelease's id1, so the menu can tell which modes a FS_QUAKE_PROBE_RERELEASE
/// leaves usable.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeRereleaseSupports(mode: c_int) -> c_int {
    fs_quake_rerelease_supports(mode) as c_int
}

/// What fs_quake_load makes of a pak0 loaded for `mode`, by whether it holds
/// a name (as the mode's filter renamed it): FS_QUAKE_PROBE_OK, _NOT_QUAKE
/// or _RERELEASE.  Quake's E1M1 and palette first, so Hexen II's own pak0 is
/// not Quake's whatever else it holds.  Then the rerelease: id's pak0 is the
/// shareware episode in every release up to 1.09, and only the 2021
/// rerelease folds the other episodes into it, so a pak0 with E2M1 is the
/// rerelease's, refused for the modes fs_quake_rerelease_supports leaves out.
/// That comes before the progs.dat a Quake-gamecode mode needs, so the menu
/// says "rerelease", not "not Quake", whatever the rerelease's progs.dat is
/// called.  Pure over `has`, so test_quake_rerelease.py runs it on
/// synthetic PAK directories.
fn fs_quake_pak0_verdict(mode: c_int, has: impl Fn(&CStr) -> bool) -> c_int {
    if !has(c"maps/e1m1.bsp") || !has(c"gfx/quakepal.lmp") {
        return FS_QUAKE_PROBE_NOT_QUAKE;
    }
    if has(c"maps/e2m1.bsp") && !fs_quake_rerelease_supports(mode) {
        return FS_QUAKE_PROBE_RERELEASE;
    }
    if mode != FS_QUAKE_MAPS && !has(c"quake/progs.dat") {
        return FS_QUAKE_PROBE_NOT_QUAKE;
    }
    FS_QUAKE_PROBE_OK
}

/// Load the PAK the setting names for `mode`.  Quake's E1M1 and palette are
/// what every mode starts from, so a PAK without them -- Hexen II's own
/// pak0.pak, say -- is refused here, not at the first map load.
/// pak0 is checked alone, before any sibling is opened.
unsafe fn fs_quake_load(
    setting: *const c_char,
    mode: c_int,
    out: &mut [c_char; MAX_OSPATH],
) -> (QuakePaks, c_int) {
    let mut set = QuakePaks::none();
    if !fs_quake_locate(setting, out) {
        let unset = setting.is_null() || *setting == 0;
        let result = if unset { FS_QUAKE_PROBE_UNSET } else { FS_QUAKE_PROBE_MISSING };
        return (set, result);
    }
    let pak = fs_load_pack_file(out.as_ptr(), 0, 0, mode, None);
    if pak.is_null() {
        return (set, FS_QUAKE_PROBE_NOT_QUAKE);
    }
    let verdict = fs_quake_pak0_verdict(mode, |name| fs_quake_pack_has(pak, name));
    if verdict != FS_QUAKE_PROBE_OK {
        fs_free_pack(pak);
        return (set, verdict);
    }
    set.pak[0] = pak;
    set.count = 1;
    fs_quake_add_siblings(&mut set, out.as_ptr(), mode);
    (set, FS_QUAKE_PROBE_OK)
}

/// `FS_QuakeProbe` results, `FS_QUAKE_PROBE_*` in quakefs.h.
const FS_QUAKE_PROBE_OK: c_int = 0;
const FS_QUAKE_PROBE_UNSET: c_int = 1;
const FS_QUAKE_PROBE_MISSING: c_int = 2;
const FS_QUAKE_PROBE_NOT_QUAKE: c_int = 3;
const FS_QUAKE_PROBE_RERELEASE: c_int = 4;

/// `FS_QuakeProbe` -- would `setting` work for a Quake mode?  The menu asks
/// this to say what is wrong before the player picks a mode.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeProbe(
    setting: *const c_char,
    found: *mut c_char,
    foundsize: usize,
    is_registered: *mut c_int,
) -> c_int {
    let mut path = [0 as c_char; MAX_OSPATH];
    // A look, not a mount: opening the menu must not mark the game modified.
    let flags = gameflags;
    let (mut set, result) = fs_quake_load(setting, FS_QUAKE_PROGS, &mut path);
    gameflags = flags;
    FS_QUAKE_PROBE_FROM = FS_QUAKE_FROM;
    FS_QUAKE_PROBE_FOUND = FS_QUAKE_FOUND;
    if !is_registered.is_null() {
        *is_registered = fs_quake_registered(&set) as c_int;
    }
    fs_quake_free_paks(&mut set);
    if !found.is_null() && foundsize > 0 {
        // fs_quake_find leaves its last miss in `path`
        let located = result != FS_QUAKE_PROBE_UNSET && result != FS_QUAKE_PROBE_MISSING;
        q_strlcpy(found, if located { path.as_ptr() } else { c"".as_ptr() }, foundsize);
    }
    result
}

/// `FS_QuakeFoundFrom` -- where the last FS_QuakeProbe found its PAK,
/// `FS_QUAKE_FROM_*`, so the menu can say "Found Quake (Steam)".
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeFoundFrom() -> c_int {
    FS_QUAKE_PROBE_FROM
}

/// `FS_QuakeFlavors` -- which flavours the last FS_QuakeProbe's store search
/// found, `FS_QUAKE_FOUND_*`: both is when the menu asks which to play.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeFlavors() -> c_int {
    FS_QUAKE_PROBE_FOUND as c_int
}

/// `FS_QuakeFlavor` -- the flavour an unset quake_path takes when it finds
/// both, `FS_QUAKE_FLAVOR_*`; `fixed` (may be null) gets whether a
/// command-line switch chose it, which the menu cannot change.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeFlavor(fixed: *mut c_int) -> c_int {
    let mut f = false;
    let flavor = fs_quake_flavor(&mut f);
    if !fixed.is_null() {
        *fixed = f as c_int;
    }
    flavor
}

/// Does a PAK directory (`dir`, whole 64-byte entries) name Quake's E1M1 and
/// palette -- what fs_quake_load asks of any Quake mode's pak0?  Hexen II's
/// pak0 has the palette and no E1M1.  Pure, so test_quake_data_dir.py
/// compiles it.
fn fs_pak_dir_is_quake(dir: &[u8]) -> bool {
    let mut map = false;
    let mut pal = false;
    for entry in dir.chunks_exact(64) {
        let name = &entry[..56];
        let len = name.iter().position(|&c| c == 0).unwrap_or(56);
        map |= name[..len].eq_ignore_ascii_case(b"maps/e1m1.bsp");
        pal |= name[..len].eq_ignore_ascii_case(b"gfx/palette.lmp");
    }
    map && pal
}

/// `FS_IsQuakeData` -- is `<root>/<dir>` a Quake install, by its pak0's
/// directory (fs_pak_dir_is_quake)?  Such a folder is not a Hexen II mod,
/// whatever it is named (#1238).  Reads the directory and nothing else, so
/// the Mods menu can ask it of every folder without mounting or printing.
#[no_mangle]
pub unsafe extern "C" fn FS_IsQuakeData(root: *const c_char, dir: *const c_char) -> c_int {
    let mut folder = [0 as c_char; MAX_OSPATH];
    let mut pak0 = [0 as c_char; MAX_OSPATH];
    let n = q_snprintf(folder.as_mut_ptr(), MAX_OSPATH, c"%s/%s".as_ptr(), root, dir);
    if n < 0 || n as usize >= MAX_OSPATH || Sys_FileType(folder.as_ptr()) != FS_ENT_DIRECTORY {
        return 0;
    }
    if !quakestore::find_pak0(folder.as_ptr(), &mut pak0) {
        return 0;
    }
    let handle = fs_fopen(pak0.as_ptr(), c"rb".as_ptr());
    if handle.is_null() {
        return 0;
    }
    let mut header: PackHeaderC = core::mem::zeroed();
    let mut quake = false;
    if fread(
        (&mut header as *mut PackHeaderC).cast::<c_void>(),
        1,
        core::mem::size_of::<PackHeaderC>(),
        handle,
    ) == core::mem::size_of::<PackHeaderC>()
        && header.id[..4].iter().map(|&c| c as u8).eq(*b"PACK")
    {
        let dirofs = little_long(header.dirofs);
        let dirlen = little_long(header.dirlen);
        let entsize = core::mem::size_of::<PackFileC>() as c_int;
        if dirofs >= 0
            && dirlen > 0
            && dirlen % entsize == 0
            && dirlen <= MAX_FILES_IN_PACK * entsize
            && fseek(handle, dirofs as c_long, SEEK_SET) == 0
        {
            let buf = malloc(dirlen as usize).cast::<u8>();
            if !buf.is_null() {
                if fread(buf.cast::<c_void>(), 1, dirlen as usize, handle) == dirlen as usize {
                    quake = fs_pak_dir_is_quake(core::slice::from_raw_parts(buf, dirlen as usize));
                }
                free(buf.cast::<c_void>());
            }
        }
    }
    fclose(handle);
    quake as c_int
}

/// Host_Game_f's half of fs_quake_load: the PAK, or a message and null.
unsafe fn fs_quake_open(
    setting: *const c_char,
    mode: c_int,
    out: &mut [c_char; MAX_OSPATH],
) -> QuakePaks {
    let (set, result) = fs_quake_load(setting, mode, out);
    match result {
        FS_QUAKE_PROBE_OK => {
            CON_Printf(
                PRINT_NORMAL,
                c"Quake from %s: %s\n".as_ptr(),
                quakestore::from_name(FS_QUAKE_FROM).as_ptr(),
                out.as_ptr(),
            );
            // Where Ironwail would have asked: say there was a choice.
            let mut fixed = false;
            if FS_QUAKE_FOUND == quakestore::FOUND_ORIGINAL | quakestore::FOUND_RERELEASE
                && fs_quake_flavor(&mut fixed) == quakestore::FLAVOR_ASK
            {
                CON_Printf(
                    PRINT_NORMAL,
                    c"The 2021 rerelease is installed too; Mods > Quake, quake_flavor or -remastered picks it\n"
                        .as_ptr(),
                );
            }
        }
        // The menu registers quake_path, so the dedicated servers have none.
        FS_QUAKE_PROBE_UNSET if Cvar_FindVar(c"quake_path".as_ptr()).is_null() => CON_Printf(
            PRINT_NORMAL,
            c"Quake modes need the client; use -quakemaps with -quakeprogs, -quakecross or -quakeplayer here\n"
                .as_ptr(),
        ),
        FS_QUAKE_PROBE_UNSET => CON_Printf(
            PRINT_NORMAL,
            c"No Quake data: put Quake's id1 folder in %s, or set quake_path (no Steam, GOG or Epic Quake was found)\n".as_ptr(),
            FS_GetBasedir(),
        ),
        FS_QUAKE_PROBE_MISSING
            if fs_quake_path_kind(CStr::from_ptr(setting).to_bytes()) == FS_QUAKE_PATH_RELATIVE =>
        {
            CON_Printf(
                PRINT_NORMAL,
                c"No PAK0.PAK at quake_path \"%s\" (relative to %s)\n".as_ptr(),
                setting,
                FS_GetBasedir(),
            )
        }
        FS_QUAKE_PROBE_MISSING => CON_Printf(
            PRINT_NORMAL,
            c"No PAK0.PAK at quake_path \"%s\"\n".as_ptr(),
            setting,
        ),
        FS_QUAKE_PROBE_RERELEASE => CON_Printf(
            PRINT_NORMAL,
            c"%s is the 2021 rerelease's, which this mode does not run (#1191); point quake_path at the original id1 with PAK0.PAK and PAK1.PAK\n"
                .as_ptr(),
            out.as_ptr(),
        ),
        _ => CON_Printf(
            PRINT_NORMAL,
            c"%s is not Quake's PAK0.PAK (needs maps/e1m1.bsp, gfx/palette.lmp and progs.dat)\n"
                .as_ptr(),
            out.as_ptr(),
        ),
    }
    set
}

/// Take every Quake PAK off the search path: pak0 and all after it.
unsafe fn fs_quake_unmount() {
    // The searchpaths change: an open lookup batch starts over (#1225).
    FS_LookupBatchInvalidate();
    let mut link: *mut *mut SearchPathC = &raw mut FS_SEARCHPATHS;
    while !(*link).is_null() {
        let search = *link;
        if (*search).path_id == 0 && !(*search).pack.is_null() {
            sys_print1(
                c"Removed packfile %s\n".as_ptr(),
                (*(*search).pack).filename.as_ptr(),
            );
            *link = (*search).next;
            fs_free_pack((*search).pack);
            Z_Free(search.cast::<c_void>());
            continue;
        }
        link = &raw mut (*search).next;
    }
    FS_QUAKE_MODE = FS_QUAKE_NONE;
    FS_QUAKE_REGISTERED = false;
    FS_QUAKE_RERELEASE = false;
    FS_QUAKE_PAK[0] = 0;
    FS_QUAKE_GEN = FS_QUAKE_GEN.wrapping_add(1);
}

/// Replace whatever Quake PAKs are mounted with `set`, for `mode`; `path` is
/// its pak0.  Below data1: ordinary gamedirs start at 1 and double, so 0 is
/// reserved for these archives and ED_LoadFromFile can identify their maps.
/// The last PAK goes first, so it overrides the ones before it, as each
/// COM_AddGameDirectory PAK does the last.
unsafe fn fs_quake_install(set: &QuakePaks, mode: c_int, path: *const c_char) {
    fs_quake_unmount();
    let mut tail = FS_SEARCHPATHS;
    while !(*tail).next.is_null() {
        tail = (*tail).next;
    }
    for &pak in set.pak[..set.count].iter().rev() {
        let search = Z_Malloc(core::mem::size_of::<SearchPathC>() as c_int, Z_MAINZONE)
            .cast::<SearchPathC>();
        (*search).pack = pak;
        (*search).path_id = 0;
        (*tail).next = search;
        tail = search;
    }
    FS_QUAKE_MODE = mode;
    FS_QUAKE_REGISTERED = fs_quake_registered(set);
    FS_QUAKE_RERELEASE = fs_quake_set_rerelease(set);
    q_strlcpy((&raw mut FS_QUAKE_PAK).cast::<c_char>(), path, MAX_OSPATH);
    CON_Printf(
        PRINT_NORMAL,
        if FS_QUAKE_REGISTERED {
            c"Quake: registered, %d PAK(s)\n".as_ptr()
        } else {
            c"Quake: shareware, %d PAK(s)\n".as_ptr()
        },
        set.count as c_int,
    );
}

/// Whether the mount matches what `game <dir>` would mount: always for a
/// gamedir that is no Quake mode, else that mode from quake_path's PAK.
unsafe fn fs_quake_mount_current(dir: *const c_char) -> bool {
    // The searchpaths change: an open lookup batch starts over (#1225).
    FS_LookupBatchInvalidate();
    let mode = FS_QuakeModeForGame(dir);
    if mode == FS_QUAKE_NONE {
        return true;
    }
    let mut path = [0 as c_char; MAX_OSPATH];
    FS_QUAKE_MODE == mode
        && fs_quake_locate(Cvar_VariableString(c"quake_path".as_ptr()), &mut path)
        && strcmp(path.as_ptr(), (&raw const FS_QUAKE_PAK).cast::<c_char>()) == 0
}

/// Leaving a Quake mode's gamedir: back to what the command line asked for.
unsafe fn fs_quake_restore_startup() {
    if FS_QUAKE_MODE == FS_QUAKE_STARTUP_MODE
        && (FS_QUAKE_STARTUP_PAK.is_null()
            || strcmp((&raw const FS_QUAKE_PAK).cast::<c_char>(), FS_QUAKE_STARTUP_PAK) == 0)
    {
        return;
    }
    fs_quake_unmount();
    if FS_QUAKE_STARTUP_PAK.is_null() {
        return;
    }
    let set = fs_quake_load_paks(FS_QUAKE_STARTUP_PAK, FS_QUAKE_STARTUP_MODE);
    if set.count == 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"No usable Quake maps in %s\n".as_ptr(),
            FS_QUAKE_STARTUP_PAK,
        );
        return;
    }
    fs_quake_install(&set, FS_QUAKE_STARTUP_MODE, FS_QUAKE_STARTUP_PAK);
}

//============================================================================
// FS_Init
//============================================================================

/// `ENABLE_OLD_RETAIL` and `ENABLE_OLD_DEMO` from engine/h2shared/h2config.h
/// :101 and :119 -- both 0 in this tree, so both refusals are live.
const ENABLE_OLD_RETAIL: c_int = 0;
const ENABLE_OLD_DEMO: c_int = 0;
/// `PROTOCOL_RAVEN_111` from engine/hexen2/protocol.h:29.
const PROTOCOL_RAVEN_111: c_int = 18;

/// `FS_TestDataOptIn` -- `-testdata`: run on synthetic, project-generated
/// content (tools/mk-synth-testgame.py) so CI can exercise the renderer with
/// no Raven data anywhere (uhexen2-3vmk).  Needs the flag AND
/// basedir/data1/hexenwail-testdata.txt starting with the magic line AND no
/// pak of any kind recognised in data1 (gameflags 0, which a mod pak sets
/// too), so no real install reaches it.  It grants
/// nothing else: not registered, not demo, not -game.  Absent from the
/// browser build, as the C's `#if !defined(__EMSCRIPTEN__)` arm is.
#[cfg(not(target_os = "emscripten"))]
unsafe fn fs_test_data_opt_in() -> bool {
    const MAGIC: &[u8] = b"HEXENWAIL SYNTHETIC TEST DATA 1\n";
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut head = [0u8; MAGIC.len()];
    let mut err: c_int = 0;

    if COM_CheckParm(c"-testdata".as_ptr()) == 0 || gameflags != 0 {
        return false;
    }
    FS_MakePath_BUF(
        MAKEPATH_BASEDIR,
        &mut err,
        path.as_mut_ptr(),
        MAX_OSPATH,
        c"data1/hexenwail-testdata.txt".as_ptr(),
    );
    if err != 0 {
        return false;
    }
    let f = fs_fopen(path.as_ptr(), c"rb".as_ptr());
    if f.is_null() {
        return false;
    }
    let got = fread(head.as_mut_ptr().cast::<c_void>(), 1, head.len(), f);
    fclose(f);
    got == head.len() && head == *MAGIC
}
#[cfg(target_os = "emscripten")]
unsafe fn fs_test_data_opt_in() -> bool {
    false
}

/// Count only the final mounts, after mission pack rollback and -game.
unsafe fn fs_report_packs() {
    let (mut packs, mut files) = (0u32, 0u32);
    let mut s = FS_SEARCHPATHS;
    while !s.is_null() {
        if !(*s).pack.is_null() {
            files += (*(*s).pack).numfiles as u32;
            packs += 1;
        } else if !(*s).zip.is_null() {
            files += (*(*s).zip).numfiles as u32;
            packs += 1;
        }
        s = (*s).next;
    }
    if packs == 0 {
        return;
    }

    // Con_Count: at most ten digits, three separators and the terminator.
    let mut count = [0u8; 14];
    let mut start = count.len() - 1;
    let mut n = files;
    while n != 0 {
        if (count.len() - start) % 4 == 0 {
            start -= 1;
            count[start] = b',';
        }
        start -= 1;
        count[start] = b'0' + (n % 10) as u8;
        n /= 10;
    }
    CON_Printf(
        PRINT_SYS,
        c"Loaded %u pack%s (%s file%s)\n".as_ptr(),
        packs,
        if packs == 1 { c"" } else { c"s" }.as_ptr(),
        count.as_ptr().add(start).cast::<c_char>(),
        if files == 1 { c"" } else { c"s" }.as_ptr(),
    );
}

/// `FS_Init` -- the whole search path, in the C's order, because that order is
/// what gives the paths their meaning: data1 and its paks, then the checks
/// that decide whether this is a real installation at all, then the mission
/// pack, then hw for HexenWorld, and only then any -game/-mod override.
///
/// The H2MP branch of the mission-pack selection is dead in this tree
/// (h2config.h undefines it), so only the H2W and plain forms are ported; the
/// C's `#if !defined(H2W)` guards on `sv_protocol` and on the modified-games
/// refusal are the shim's QuakeFS_TargetOldProtocolRequest and
/// QuakeFS_TargetIsH2W, since `sv_protocol` does not exist in hwsv.
#[no_mangle]
pub unsafe extern "C" fn FS_Init() {
    let mut check_portals: c_int = 0;
    let client = QuakeFS_TargetHasConsole() != 0;
    let info = if client { PRINT_SYS } else { PRINT_NORMAL };

    Cvar_RegisterVariable(&raw mut oem);
    Cvar_RegisterVariable(&raw mut registered);

    Cmd_AddCommand(c"path".as_ptr(), Some(fs_path_f));
    // The five client-only ones, behind the predicate: a command that exists
    // in one target and not another is observable through Cmd_Exists.
    if QuakeFS_TargetHasClientCommands() != 0 {
        Cmd_AddCommand(c"maplist".as_ptr(), Some(FS_Maplist_f));
        Cmd_AddCommand(c"randmap".as_ptr(), Some(FS_RandMap_f));
        Cmd_AddCommand(c"skies".as_ptr(), Some(FS_Skies_f));
        Cmd_AddCommand(c"games".as_ptr(), Some(FS_Games_f));
        Cmd_AddCommand(c"game".as_ptr(), Some(Host_Game_f));
    }

    // -basedir <path> overrides the system supplied base directory
    let i = COM_CheckParm(c"-basedir".as_ptr());
    if i != 0 && i < (*host_parms).argc - 1 {
        FS_BASEDIR = *(*host_parms).argv.add((i + 1) as usize);
        if *FS_BASEDIR == 0 {
            Sys_Error(c"Bad argument to -basedir".as_ptr());
        }
        if !do_userdirs() {
            (*host_parms).userdir = *(*host_parms).argv.add((i + 1) as usize);
        }
        if !client {
            CON_Printf(
                PRINT_TERMONLY,
                c"%s: basedir changed to: %s\n".as_ptr(),
                c"FS_Init".as_ptr(),
                FS_BASEDIR,
            );
        }
    } else {
        FS_BASEDIR = (*host_parms).basedir;
    }
    if client {
        CON_Printf(info, c"\nGame directory: %s\n".as_ptr(), FS_BASEDIR);
        CON_Printf(info, c"User directory: %s\n".as_ptr(), (*host_parms).userdir);
    }

    // step 1: start up with data1 by default
    fs_add_game_directory(c"data1".as_ptr(), 1);

    if (gameflags & GAME_REGISTERED0) != 0 && (gameflags & GAME_REGISTERED1) != 0 {
        gameflags |= GAME_REGISTERED;
    }
    if (gameflags & GAME_OEM0) != 0 && (gameflags & GAME_OEM2) != 0 {
        gameflags |= GAME_OEM;
    }
    if (gameflags & GAME_OLD_CDROM0) != 0 && (gameflags & GAME_OLD_CDROM1) != 0 {
        gameflags |= GAME_REGISTERED_OLD;
    }
    if (gameflags & GAME_OLD_OEM0) != 0 && (gameflags & GAME_OLD_OEM2) != 0 {
        gameflags |= GAME_OLD_OEM;
    }

    // check for bad installations (mix'n'match data)
    let registered_bits = GAME_REGISTERED | GAME_REGISTERED_OLD;
    let demos = GAME_DEMO | GAME_OLD_DEMO;
    let oems = GAME_OEM0 | GAME_OLD_OEM0 | GAME_OEM2 | GAME_OLD_OEM2;
    if (gameflags & GAME_REGISTERED0 != 0 && gameflags & GAME_OLD_CDROM1 != 0)
        || (gameflags & GAME_REGISTERED1 != 0 && gameflags & GAME_OLD_CDROM0 != 0)
        || (gameflags & (GAME_OEM2 | GAME_OLD_OEM2) != 0 && gameflags & (registered_bits | demos) != 0)
        || (gameflags & (GAME_REGISTERED1 | GAME_OLD_CDROM1) != 0
            && gameflags & (demos | oems) != 0)
    {
        Sys_Error(c"Bad Hexen II installation: mixed data from incompatible versions".as_ptr());
    }

    if ENABLE_OLD_DEMO == 0 && (gameflags & GAME_OLD_DEMO) != 0 {
        Sys_Error(c"Old version of Hexen II demo isn't supported".as_ptr());
    }
    if ENABLE_OLD_RETAIL == 0
        && (gameflags & (GAME_OLD_CDROM0 | GAME_OLD_CDROM1 | GAME_OLD_OEM0 | GAME_OLD_OEM2)) != 0
    {
        Sys_Error(c"You must patch your installation with Raven's 1.11 update".as_ptr());
    }

    // finish the base filesystem setup
    if (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0 {
        Cvar_SetROM(c"registered".as_ptr(), c"1".as_ptr());
        CON_Printf(info, c"Game: Hexen II (registered)\n".as_ptr());
    } else if (gameflags & GAME_OEM) != 0 {
        Cvar_SetROM(c"oem".as_ptr(), c"1".as_ptr());
        CON_Printf(info, c"Game: Hexen II (OEM, Continent of Blackmarsh)\n".as_ptr());
    } else if (gameflags & (GAME_DEMO | GAME_OLD_DEMO)) != 0 {
        CON_Printf(info, c"Game: Hexen II (demo)\n".as_ptr());
    } else if fs_test_data_opt_in() {
        CON_Printf(
            PRINT_TERMONLY,
            c"*** TEST DATA MODE: synthetic content, not Hexen II (-testdata) ***\n".as_ptr(),
        );
    } else {
        // No proper Raven data.  The Windows and Unix forms differ only in how
        // they name the fetch helper; the browser form names the launcher's
        // import controls and demo button instead, matching the C's
        // __EMSCRIPTEN__ arm, and the text is the C's verbatim
        // (uhexen2-49ep, uhexen2-bmj9).
        #[cfg(target_os = "emscripten")]
        Sys_Error(
            c"Unable to find a proper Hexen II installation.\n\nWanted a \"data1\" directory containing pak0.pak, but no\ngame data has been imported into the launcher yet.\n\nIf you own Hexen II (Steam, GOG or the CD), import that\ninstallation's data1 directory with the launcher's import\ncontrols -- loose files or a .zip both work.\n\nIf you don't, the free three-level 1997 demo works. Press\n\"Get the free demo (13 MB)\" in the launcher: it downloads\nRaven's November 1997 demo, verifies it against known hashes,\nand installs it for you."
                .as_ptr(),
        );
        #[cfg(all(not(target_os = "emscripten"), windows))]
        Sys_Error(
            c"Unable to find a proper Hexen II installation.\n\nWanted a \"data1\" directory containing pak0.pak, under:\n    %s\n\nIf you own Hexen II (Steam, GOG or the CD), copy that\ninstallation's data1 directory to the path above.\n\nFor the free 1997 demo, extract its data1 folder beside\nhexenwail.exe in a separate installation. See BUILD_INFO.txt."
                .as_ptr(),
            FS_BASEDIR,
        );
        #[cfg(all(not(target_os = "emscripten"), not(windows)))]
        Sys_Error(
            c"Unable to find a proper Hexen II installation.\n\nWanted a \"data1\" directory containing pak0.pak, under:\n    %s\n\nIf you own Hexen II (Steam, GOG or the CD), copy that\ninstallation's data1 directory to the path above.\n\nIf you don't, the free three-level 1997 demo works. A\nhelper that downloads and verifies it ships next to this\nexecutable:\n    ./get_demo.sh\n\nIn a source checkout it is scripts/get_demo.sh instead, or\nrun: nix run .#get-demo -- \"%s\""
                .as_ptr(),
            FS_BASEDIR,
            FS_BASEDIR,
        );
    }

    if (gameflags & (GAME_OLD_DEMO | GAME_REGISTERED_OLD | GAME_OLD_OEM)) != 0 {
        CON_Printf(
            PRINT_TERMONLY,
            c"Using old/unsupported, pre-1.11 version pak files.\n".as_ptr(),
        );
    }
    if (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0 {
        if CheckRegistered() != 0 {
            Sys_Error(c"Unable to verify retail version data.".as_ptr());
        }
    }
    let maps = COM_CheckParm(c"-quakemaps".as_ptr());
    if COM_CheckParm(c"-quakecross".as_ptr()) != 0 {
        if maps == 0 {
            Sys_Error(c"-quakecross requires -quakemaps <pak>".as_ptr());
        }
        if COM_CheckParm(c"-quakeprogs".as_ptr()) != 0 {
            Sys_Error(c"Choose either -quakecross or -quakeprogs".as_ptr());
        }
    }
    if maps == 0 && COM_CheckParm(c"-quakeprogs".as_ptr()) != 0 {
        Sys_Error(c"-quakeprogs requires -quakemaps <pak>".as_ptr());
    }
    // Mode 2 (#1174): the Quake player on Hexen II maps.
    if COM_CheckParm(c"-quakeplayer".as_ptr()) != 0 {
        if maps == 0 {
            Sys_Error(c"-quakeplayer requires -quakemaps <pak>".as_ptr());
        }
        if COM_CheckParm(c"-quakecross".as_ptr()) != 0
            || COM_CheckParm(c"-quakeprogs".as_ptr()) != 0
        {
            Sys_Error(c"Choose one of -quakeplayer, -quakecross or -quakeprogs".as_ptr());
        }
    }
    if maps != 0 && QuakeFS_TargetIsH2W() == 0 {
        if maps >= (*host_parms).argc - 1 {
            Sys_Error(c"-quakemaps requires a Quake PAK path".as_ptr());
        }
        let path = *(*host_parms).argv.add((maps + 1) as usize);
        let mode = if COM_CheckParm(c"-quakecross".as_ptr()) != 0 {
            FS_QUAKE_CROSS
        } else if COM_CheckParm(c"-quakeplayer".as_ptr()) != 0 {
            FS_QUAKE_PLAYER
        } else if COM_CheckParm(c"-quakeprogs".as_ptr()) != 0 {
            FS_QUAKE_PROGS
        } else {
            FS_QUAKE_MAPS
        };
        let set = fs_quake_load_paks(path, mode);
        if set.count == 0 {
            Sys_Error(c"No usable Quake maps in %s".as_ptr(), path);
        }
        // The menu's refusal, for the command line's mode (#1191).
        if fs_quake_pak0_verdict(mode, |name| fs_quake_pack_has(set.pak[0], name))
            == FS_QUAKE_PROBE_RERELEASE
        {
            Sys_Error(
                c"%s is the 2021 rerelease's, which this mode does not run (#1191)"
                    .as_ptr(),
                path,
            );
        }
        // Remembered so a game switch out of a menu-picked Quake mode puts
        // the command line's archive and mode back (fs_quake_follow_game).
        FS_QUAKE_STARTUP_PAK = path;
        FS_QUAKE_STARTUP_MODE = mode;
        fs_quake_install(&set, mode, path);
    }

    // C: `#if !(defined(H2W) && defined(SERVERONLY))`, i.e. everywhere but
    // hwsv.  This used to read a QuakeFS_TargetIsServerOnly() that was h2ded:
    // the inverse, so h2ded ran modified content on demo data and hwsv
    // refused what C hwsv accepted.  QuakeFS_TargetIsH2W is hwsv alone.
    if QuakeFS_TargetIsH2W() == 0
        && (gameflags & GAME_MODIFIED) != 0
        && (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) == 0
    {
        Sys_Error(
            c"You must have the full version of Hexen II to play modified games".as_ptr(),
        );
    }

    // Mark the end of step 1.  Everything at or below this point is the base
    // game and nothing else; Host_Game_f unwinds here to return to data1.
    // uhexen2-5vb6.
    FS_BASE_NOMP_SEARCHPATHS = FS_SEARCHPATHS;

    // step 2: portals directory (mission pack)
    if QuakeFS_TargetIsH2W() != 0 {
        // hwsv: portals only for a registered install, and -noportals wins
        if COM_CheckParm(c"-noportals".as_ptr()) == 0
            && (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0
        {
            check_portals = 1;
        }
    } else {
        if COM_CheckParm(c"-noportals".as_ptr()) != 0 {
            check_portals = 0;
        } else {
            check_portals = if COM_CheckParm(c"-portals".as_ptr()) != 0
                || COM_CheckParm(c"-missionpack".as_ptr()) != 0
                || COM_CheckParm(c"-h2mp".as_ptr()) != 0
            {
                1
            } else {
                0
            };
            let mut i = COM_CheckParm(c"-game".as_ptr());
            if i != 0 && i < (*host_parms).argc - 1 {
                check_portals = 1;
            }
            i = COM_CheckParm(c"-mod".as_ptr());
            if i != 0 && i < (*host_parms).argc - 1 {
                check_portals = 1;
            }
        }
        if check_portals != 0 && (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) == 0 {
            Sys_Error(
                c"Portal of Praevus requires registered version of Hexen II".as_ptr(),
            );
        }
    }
    // The old-protocol refusal is a non-H2W guard in the C, and the shim
    // answers it: hwsv has no sv_protocol to ask about.
    if QuakeFS_TargetOldProtocolRequest() != 0 && check_portals != 0 {
        Sys_Error(c"Old protocol request not compatible with the Mission Pack".as_ptr());
    }

    if check_portals != 0 {
        let mark = FS_SEARCHPATHS;
        fs_add_game_directory(c"portals".as_ptr(), 1);
        if (gameflags & GAME_PORTALS) == 0 {
            // back out searchpaths from invalid mission pack installations,
            // because the portals directory is reserved for the mission pack
            CON_Printf(
                info,
                c"WARNING: Missing or invalid mission pack installation. Using data1.\n".as_ptr(),
            );

            fs_unwind_searchpaths(mark, 1);
            // back to data1 -- all three, the way Host_Game_f's own
            // reset-to-data1 does it, since leaving fs_gamedir_nopath on
            // "portals" while the path holds only data1 makes the engine
            // misreport which game it is running (uhexen2-1bmj).
            qerr_strlcpy(
                c"FS_Init".as_ptr(),
                3471,
                (&raw mut fs_gamedir_nopath).cast::<c_char>(),
                c"data1".as_ptr(),
                MAX_QPATH,
            );
            FS_MakePath_BUF(
                MAKEPATH_BASEDIR,
                core::ptr::null_mut(),
                (&raw mut FS_GAMEDIR).cast::<c_char>(),
                MAX_OSPATH,
                c"data1".as_ptr(),
            );
            FS_MakePath_BUF(
                MAKEPATH_USERBASE,
                core::ptr::null_mut(),
                (&raw mut FS_USERDIR).cast::<c_char>(),
                MAX_OSPATH,
                c"data1".as_ptr(),
            );
        }
        // nothing to do on success: the portals entry stays where
        // FS_AddGameDirectory put it, below fs_base_searchpaths.
    }

    // step 3: hw directory (hexenworld)
    if QuakeFS_TargetIsH2W() != 0 {
        fs_add_game_directory(c"hw".as_ptr(), 1);
        if (gameflags & GAME_HEXENWORLD) == 0 {
            Sys_Error(c"You must have the HexenWorld data installed".as_ptr());
        }
        // hw is added ABOVE portals, so one pointer cannot mark a base that
        // keeps hw and drops the mission pack; HexenWorld never rolls back to
        // data1 at runtime, so the two marks collapse.
        FS_BASE_NOMP_SEARCHPATHS = FS_SEARCHPATHS;
    }

    // this is the end of our base searchpath: any gamedirs set later, from
    // -game, exec'd configs or the server, are freed up to here.
    FS_BASE_SEARCHPATHS = FS_SEARCHPATHS;

    let mut i = COM_CheckParm(c"-game".as_ptr());
    if i == 0 {
        i = COM_CheckParm(c"-mod".as_ptr());
    }
    // -quakeplayer plays in the mode's own gamedir, as the menu row's `game
    // quake-player` does, so New Game asks Quake's skill and saves stay apart
    // (#1174).  The other switches stay in data1: tools/crossover_trace
    // stages its maps and progs there.  -game/-mod still win, and the menu's
    // registered-only gate applies here too.
    if i == 0
        && QuakeFS_TargetIsH2W() == 0
        && FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER
        && (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0
    {
        FS_Gamedir(fs_quake_game_for_mode(FS_QUAKE_PLAYER).as_ptr());
    }
    if i != 0 {
        // only registered versions can do -game/-mod
        if (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) == 0 {
            Sys_Error(
                c"You must have the full version of Hexen II to play modified games".as_ptr(),
            );
        }
        // add basedir/gamedir as an override game.  Portals sits below it
        // already (step 2 put it there), and it is deliberately not re-added
        // when step 2 rolled it back: that rollback means the mission pack
        // failed validation, and putting the directory back would serve a
        // broken install's files to the mod anyway (uhexen2-6h8x/ofgb).
        if i < (*host_parms).argc - 1 {
            fs_startup_game(*(*host_parms).argv.add((i + 1) as usize));
        }
    }
    if Zone_TargetDedicated() == 0 {
        fs_report_packs();
    }
    if QuakeFS_TargetHasConsole() == 0 {
        FS_PrintStartupNotice();
    }
}

/// What FS_Init has to tell the player, held until there is a console to
/// tell it in (#1242).
static mut FS_STARTUP_NOTICE: [c_char; 512] = [0; 512];

/// `-game`/`-mod` at launch, held to what `game <dir>` holds a runtime switch
/// to (#1238): Quake's data is refused, and a game the client cannot draw
/// leaves the base game as FS_Init built it, rather than a Sys_Error in
/// Draw_Init (#1242).
unsafe fn fs_startup_game(dir: *const c_char) {
    let notice = (&raw mut FS_STARTUP_NOTICE).cast::<c_char>();
    if FS_IsQuakeData(fs_basedir_ptr(), dir) != 0
        || FS_IsQuakeData((*host_parms).userdir, dir) != 0
    {
        q_snprintf(
            notice,
            512,
            c"\"%s\" holds Quake's data, not a Hexen II mod: %s\n".as_ptr(),
            dir,
            QuakeFS_TargetQuakeDataHint(),
        );
        return;
    }

    let mut nopath = [0 as c_char; MAX_QPATH];
    let mut gamedir = [0 as c_char; MAX_OSPATH];
    let mut userdir = [0 as c_char; MAX_OSPATH];
    q_strlcpy(nopath.as_mut_ptr(), (&raw const fs_gamedir_nopath).cast::<c_char>(), MAX_QPATH);
    q_strlcpy(gamedir.as_mut_ptr(), (&raw const FS_GAMEDIR).cast::<c_char>(), MAX_OSPATH);
    q_strlcpy(userdir.as_mut_ptr(), (&raw const FS_USERDIR).cast::<c_char>(), MAX_OSPATH);

    FS_Gamedir(dir);
    if q_strcasecmp((&raw const fs_gamedir_nopath).cast::<c_char>(), nopath.as_ptr()) == 0 {
        return; // nothing was mounted: the base game, or a reserved name
    }
    let why = QuakeFS_TargetGameUnusable();
    if why.is_null() {
        return;
    }
    q_snprintf(
        notice,
        512,
        c"Can't start in \"%s\": %s.  Staying in %s.\n".as_ptr(),
        dir,
        why,
        nopath.as_ptr(),
    );
    fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);
    q_strlcpy((&raw mut fs_gamedir_nopath).cast::<c_char>(), nopath.as_ptr(), MAX_QPATH);
    q_strlcpy((&raw mut FS_GAMEDIR).cast::<c_char>(), gamedir.as_ptr(), MAX_OSPATH);
    q_strlcpy((&raw mut FS_USERDIR).cast::<c_char>(), userdir.as_ptr(), MAX_OSPATH);
}

/// `FS_PrintStartupNotice` -- print, once, what FS_Init refused at launch.
/// The servers print it from FS_Init; the client calls this after Con_Init,
/// so the player sees it in the console too (#1242).
#[no_mangle]
pub unsafe extern "C" fn FS_PrintStartupNotice() {
    let notice = (&raw mut FS_STARTUP_NOTICE).cast::<c_char>();
    if *notice != 0 {
        CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), notice);
        *notice = 0;
    }
}

//============================================================================
// what cannot come across, and where it goes instead
//============================================================================
// `FS_MakePath_VA` (quakefs.h:239) and `FS_MakePath_VABUF` (:242) are the
// file's only two C-variadic exports, with thirteen call sites in host.c,
// host_cmd.c, menu.c, server/host_cmd.c and sv_ccmds.c.  Rust cannot *define* a
// C-variadic function on stable -- `c_variadic` is unstable, and defining one
// contradicts the crate's no-nightly, no-dependency rule -- so those two entry
// points stay in C, in a small shim beside engine/rust/quakefs_target.c that
// formats with `q_vsnprintf` and calls the non-variadic core this module owns
// (`FS_MakePath` / `FS_MakePath_BUF`).  The same applies to the internal
// `FSERR_MakePath_VABUF`, whose two callers can format through `q_snprintf`
// themselves instead, so only the exported pair needs the shim.
//
// Nothing else in the file is variadic, so this is a bounded exception rather
// than a second implementation: the path *logic* -- which base directory, the
// separator, the truncation diagnostic -- is still this module's.

//============================================================================
// the loader group
//============================================================================

/// `FS_FOpen` -- `Sys_fopen`: on Windows the path is UTF-8 and the CRT wants
/// UTF-16, which the `fopen` extern above resolves to (quakefs.c:38).
unsafe fn fs_fopen(path: *const c_char, mode: *const c_char) -> *mut LibcFile {
    fopen(path, mode)
}

/// `FS_CompareZipNames` -- the `qsort` comparator the pk3 scan sorts names
/// with.  Reproduced here with the hashinlines because it belongs to the
/// loader half of the file.
#[allow(dead_code)] // used once the directory scan lands
unsafe extern "C" fn fs_compare_zip_names(a: *const c_void, b: *const c_void) -> c_int {
    q_strcasecmp(a.cast::<c_char>(), b.cast::<c_char>())
}

/// The `sys_printf!` sites, written out: `CON_Printf` with `_PRINT_TERMONLY`.
#[inline]
unsafe fn sys_print1(fmt: *const c_char, a1: *const c_char) {
    CON_Printf(PRINT_TERMONLY, fmt, a1);
}

#[inline]
unsafe fn sys_print2i(fmt: *const c_char, a1: *const c_char, a2: c_int) {
    CON_Printf(PRINT_TERMONLY, fmt, a1, a2);
}

#[inline]
unsafe fn sys_print2u(fmt: *const c_char, a1: *const c_char, a2: c_uint) {
    CON_Printf(PRINT_TERMONLY, fmt, a1, a2);
}

#[inline]
unsafe fn sys_print2s(fmt: *const c_char, a1: *const c_char, a2: *const c_char) {
    CON_Printf(PRINT_TERMONLY, fmt, a1, a2);
}

#[inline]
unsafe fn sys_print3(fmt: *const c_char, a1: *const c_char, a2: *const c_char, a3: c_int) {
    CON_Printf(PRINT_TERMONLY, fmt, a1, a2, a3);
}

#[inline]
unsafe fn sys_print_pakfiles(fmt: *const c_char, a1: *const c_char, a2: c_int, a3: c_int) {
    CON_Printf(PRINT_TERMONLY, fmt, a1, a2, a3);
}

#[inline]
unsafe fn sys_print_zipfiles(fmt: *const c_char, a1: *const c_char, a2: c_uint, a3: c_int) {
    CON_Printf(PRINT_TERMONLY, fmt, a1, a2, a3);
}

/// `check_known_paks` -- fingerprint the container: a CRC over the pak
/// directory plus its file count, and the gamedir it was shipped in.
unsafe fn check_known_paks(dir: *const c_char, paknum: c_int, numfiles: c_int, crc: u16) -> c_uint {
    if paknum >= MAX_PAKDATA as c_int {
        return GAME_MODIFIED;
    }

    let i = paknum as usize;
    if strcmp(dir, PAKDATA[i].dirname.as_ptr()) != 0 {
        return GAME_MODIFIED; // Raven didn't ship like that
    }

    if numfiles != PAKDATA[i].numfiles {
        match paknum {
            0 => {
                if numfiles == DEMO_PAKDATA[0].numfiles && crc == DEMO_PAKDATA[0].crc as u16 {
                    return GAME_DEMO;
                }
                if numfiles == OEM0_PAKDATA[0].numfiles && crc == OEM0_PAKDATA[0].crc as u16 {
                    return GAME_OEM0;
                }
                if numfiles == OLD_PAKDATA[2].numfiles && crc == OLD_PAKDATA[2].crc as u16 {
                    return GAME_OLD_DEMO;
                }
                if numfiles == OLD_PAKDATA[0].numfiles && crc == OLD_PAKDATA[0].crc as u16 {
                    return GAME_OLD_CDROM0;
                }
                if numfiles == OLD_PAKDATA[3].numfiles && crc == OLD_PAKDATA[3].crc as u16 {
                    return GAME_OLD_OEM0;
                }
                return GAME_MODIFIED;
            }
            1 => {
                if numfiles == OLD_PAKDATA[1].numfiles && crc == OLD_PAKDATA[1].crc as u16 {
                    return GAME_OLD_CDROM1;
                }
                return GAME_MODIFIED;
            }
            2 => {
                if numfiles == OLD_PAKDATA[4].numfiles && crc == OLD_PAKDATA[4].crc as u16 {
                    return GAME_OLD_OEM2;
                }
                return GAME_MODIFIED;
            }
            4 => {
                if numfiles == OLD_PAKDATA[5].numfiles && crc == OLD_PAKDATA[5].crc as u16 {
                    return GAME_HEXENWORLD;
                }
                return GAME_MODIFIED;
            }
            _ => return GAME_MODIFIED,
        }
    }

    if crc != PAKDATA[i].crc as u16 {
        return GAME_MODIFIED;
    }

    match paknum {
        0 => GAME_REGISTERED0,
        1 => GAME_REGISTERED1,
        2 => GAME_OEM2,
        3 => GAME_PORTALS,
        4 => GAME_HEXENWORLD,
        _ => GAME_MODIFIED,
    }
}

/// `zip_has_marks` -- does this one archive hold every listed member, each at
/// its exact size?
unsafe fn zip_has_marks(
    zip: *mut ZipPackC,
    marks: &[ContentMarkC],
) -> c_int {
    for mark in marks {
        let mut found = 0;
        let key = hash_generate_key_string(&mut (*zip).hash, mark.name.as_ptr(), 0);
        let mut j = hash_first(&mut (*zip).hash, key);
        while j != -1 {
            let file = (*zip).files.add(j as usize);
            if q_strcasecmp((*file).name.as_ptr(), mark.name.as_ptr()) != 0 {
                j = hash_next(&mut (*zip).hash, j);
                continue;
            }
            // Right name, wrong size is a NO rather than a keep-looking.
            if (*file).filelen != mark.filelen {
                return 0;
            }
            found = 1;
            break;
        }
        if found == 0 {
            return 0;
        }
    }

    1
}

/// `check_known_zip` -- the container-agnostic half of `check_known_paks`:
/// ask what is inside instead of fingerprinting the archive format.
unsafe fn check_known_zip(dir: *const c_char, zip: *mut ZipPackC, whole: &mut bool) -> c_uint {
    let mut flags: c_uint = 0;
    let mut taken: c_uint = 0;

    *whole = false;

    for cd in CONTENTDATA.iter() {
        if strcmp(dir, cd.dirname.as_ptr()) != 0 {
            continue; // Raven didn't ship it there
        }
        if zip_has_marks(zip, cd.marks) != 0 {
            flags |= cd.gameflag;
            taken |= cd.supersedes;
            if (*zip).numfiles == cd.numfiles {
                *whole = true;
            }
        }
    }

    flags & !taken
}

/// `FS_ZipRead` -- miniz's I/O callback, over the same FILE the rest of the
/// file layer uses so that UTF-8 archive paths keep working on Windows.
unsafe extern "C" fn fs_zip_read(
    opaque: *mut c_void,
    ofs: u64,
    buf: *mut c_void,
    n: usize,
) -> usize {
    let f = opaque as *mut LibcFile;

    if fseek(f, ofs as c_long, SEEK_SET) != 0 {
        return 0;
    }
    fread(buf, 1, n, f)
}

/// `FS_ZipDataOffset` -- resolve where a STORED entry's bytes start, from the
/// local header rather than the central directory.
unsafe fn fs_zip_data_offset(zip: *mut ZipPackC, mut localhdr: u64) -> c_int {
    /// `ZIP_LOCALHDR_SIZE` from quakefs.c.
    const ZIP_LOCALHDR_SIZE: usize = 30;
    /// `ZIP_LOCALHDR_SIG` from quakefs.c.
    const ZIP_LOCALHDR_SIG: c_uint = 0x0403_4b50;

    let mut hdr = [0u8; ZIP_LOCALHDR_SIZE];

    if fseek((*zip).handle, localhdr as c_long, SEEK_SET) != 0 {
        return -1;
    }
    if fread(
        hdr.as_mut_ptr().cast::<c_void>(),
        1,
        ZIP_LOCALHDR_SIZE,
        (*zip).handle,
    ) != ZIP_LOCALHDR_SIZE
    {
        return -1;
    }

    // little-endian on the wire regardless of host byte order
    let sig = hdr[0] as c_uint
        | (hdr[1] as c_uint) << 8
        | (hdr[2] as c_uint) << 16
        | (hdr[3] as c_uint) << 24;
    if sig != ZIP_LOCALHDR_SIG {
        return -1;
    }

    let namelen = hdr[26] as c_uint | (hdr[27] as c_uint) << 8;
    let extralen = hdr[28] as c_uint | (hdr[29] as c_uint) << 8;

    localhdr += ZIP_LOCALHDR_SIZE as u64 + namelen as u64 + extralen as u64;
    if localhdr > 0x7fff_ffffu64 {
        return -1; // past what fseek()/filepos can address; inflate instead
    }

    localhdr as c_int
}

unsafe fn fs_detail_flags() -> c_uint {
    if Zone_TargetDedicated() != 0 { PRINT_TERMONLY } else { 4 | 8 | PRINT_DEVEL }
}

/// Individual packs belong in developer output and the `path` command.
unsafe fn fs_report_pack(mut path: *const c_char, files: c_int, zip: bool) {
    let flags = fs_detail_flags();
    if flags == PRINT_TERMONLY {
        CON_Printf(
            flags,
            c"Added %s %s (%i files)\n".as_ptr(),
            if zip { c"archive" } else { c"packfile" }.as_ptr(),
            path,
            files,
        );
        return;
    }
    if !FS_BASEDIR.is_null() && *FS_BASEDIR != 0 {
        let len = strlen(FS_BASEDIR);
        if strncmp(path, FS_BASEDIR, len) == 0 {
            if is_dir_separator(*path.add(len)) {
                path = path.add(len + 1);
            } else if is_dir_separator(*FS_BASEDIR.add(len - 1)) {
                path = path.add(len);
            }
        }
    }
    CON_Printf(
        flags,
        c"Pack: %s (%i file%s)\n".as_ptr(),
        path,
        files,
        if files == 1 { c"" } else { c"s" }.as_ptr(),
    );
}

/// `FS_LoadPackFile` -- load a pak's header and directory into a new
/// `pack_t`.
unsafe fn fs_load_pack_file(
    packfile: *const c_char,
    paknum: c_int,
    base_fs: c_int,
    quake: c_int,
    preview: Option<&mut c_uint>,
) -> *mut PackC {
    // A Quake PAK mounted for one of the FS_QUAKE_* modes; FS_QUAKE_NONE is
    // every ordinary pak.
    let maps_only = quake != FS_QUAKE_NONE;
    let mut header: PackHeaderC = core::mem::zeroed();
    let mut info = [PackFileC {
        name: [0; PAK_PATH_LENGTH],
        filepos: 0,
        filelen: 0,
    }; MAX_FILES_IN_PACK as usize];

    let packhandle = fs_fopen(packfile, c"rb".as_ptr());
    if packhandle.is_null() {
        return core::ptr::null_mut();
    }

    // The pak's size bounds its directory and every entry in it (r37 audit,
    // bugs 13, 21, 22).  quakefs.c:FS_LoadPackFile, line for line.
    if fseek(packhandle, 0, SEEK_END) != 0 {
        sys_print1(c"WARNING: %s is not a packfile, ignored\n".as_ptr(), packfile);
        fclose(packhandle);
        return core::ptr::null_mut();
    }
    let paksize: c_long = ftell(packhandle);
    if paksize <= 0 || fseek(packhandle, 0, SEEK_SET) != 0 {
        sys_print1(c"WARNING: %s is not a packfile, ignored\n".as_ptr(), packfile);
        fclose(packhandle);
        return core::ptr::null_mut();
    }

    if fread(
        (&mut header as *mut PackHeaderC).cast::<c_void>(),
        1,
        core::mem::size_of::<PackHeaderC>(),
        packhandle,
    ) != core::mem::size_of::<PackHeaderC>()
        || header.id[0] != b'P' as c_char
        || header.id[1] != b'A' as c_char
        || header.id[2] != b'C' as c_char
        || header.id[3] != b'K' as c_char
    {
        sys_print1(c"WARNING: %s is not a packfile, ignored\n".as_ptr(), packfile);
        fclose(packhandle);
        return core::ptr::null_mut();
    }

    header.dirofs = little_long(header.dirofs);
    header.dirlen = little_long(header.dirlen);

    // The directory is read into info[] below, so dirlen itself has to fit
    // it, not just the entry count dirlen / sizeof(dpackfile_t) rounds down
    // to: dirlen = 131135 claims 2048 entries and then writes 63 bytes past
    // the array.  A ragged dirlen is not a whole number of entries either.
    // And the directory has to lie inside the file.
    let entsize = core::mem::size_of::<PackFileC>() as c_int;
    if header.dirlen < 0
        || header.dirofs < 0
        || header.dirlen % entsize != 0
        || header.dirlen > MAX_FILES_IN_PACK * entsize
        // In i64, not c_long: c_long is 32 bits on Windows, where the sum of
        // two in-range ints can wrap negative and pass.
        || header.dirofs as i64 + header.dirlen as i64 > paksize as i64
    {
        sys_print_pakfiles(
            c"WARNING: %s has a bad directory (dirlen: %i, dirofs: %i), ignored\n".as_ptr(),
            packfile,
            header.dirlen,
            header.dirofs,
        );
        fclose(packhandle);
        return core::ptr::null_mut();
    }

    let numpackfiles = header.dirlen / entsize;

    if numpackfiles == 0 {
        sys_print1(c"WARNING: %s has no files, ignored\n".as_ptr(), packfile);
        fclose(packhandle);
        return core::ptr::null_mut();
    }

    // malloc, NOT Z_Malloc: one full pak's directory is 7% of the client's
    // 2 MB zone and a mod shipping a dozen would exhaust it (uhexen2-mm4l).
    let newfiles = malloc(numpackfiles as usize * core::mem::size_of::<PakFilesC>()).cast::<PakFilesC>();
    if newfiles.is_null() {
        Sys_Error(
            c"%s: out of memory for %i pak entries".as_ptr(),
            c"FS_LoadPackFile".as_ptr(),
            numpackfiles,
        );
    }

    if fseek(packhandle, header.dirofs as c_long, SEEK_SET) != 0
        || fread(
            info.as_mut_ptr().cast::<c_void>(),
            1,
            header.dirlen as usize,
            packhandle,
        ) != header.dirlen as usize
    {
        sys_print1(
            c"WARNING: %s: short read on directory, ignored\n".as_ptr(),
            packfile,
        );
        free(newfiles.cast::<c_void>());
        fclose(packhandle);
        return core::ptr::null_mut();
    }

    // crc the directory
    let mut crc: u16 = 0;
    CRC_Init(&mut crc);
    for i in 0..header.dirlen as usize {
        CRC_ProcessByte(&mut crc, info.as_ptr().cast::<u8>().add(i).read());
    }

    let pack = Z_Malloc(core::mem::size_of::<PackC>() as c_int, Z_MAINZONE).cast::<PackC>();
    // get the hash table size from the number of files in the pak
    let mut i: c_int = 1;
    while i < MAX_FILES_IN_PACK {
        if i > numpackfiles {
            break;
        }
        i <<= 1;
    }
    Hash_Allocate(&mut (*pack).hash, i);

    // Parse the directory, skipping entries that cannot be served -- the same
    // per-entry refusal the zip path makes.  The name field is
    // PAK_PATH_LENGTH bytes and need not be NUL-terminated (a name using all
    // 56 is legitimate), so it is copied bounded; 56 < MAX_QPATH, so the
    // result always fits.
    let mut numfiles: c_int = 0;
    let native = quake == FS_QUAKE_PROGS || quake == FS_QUAKE_CROSS || quake == FS_QUAKE_PLAYER;
    for n in 0..numpackfiles as usize {
        let name = &info[n].name;
        let namelen = name.iter().position(|&c| c == 0).unwrap_or(PAK_PATH_LENGTH);
        if namelen == 0 {
            sys_print2i(
                c"WARNING: %s: entry %i has no name, skipped\n".as_ptr(),
                packfile,
                n as c_int,
            );
            continue;
        }
        // Private names keep Quake out of the normal palette and VM search.
        // Never expose startup scripts or configuration from a map archive.
        let mut path = core::slice::from_raw_parts(name.as_ptr().cast::<u8>(), namelen);
        // "quake/" + a 56-byte PAK name still fits the 64-byte entry name.
        let mut private = [0u8; 6 + PAK_PATH_LENGTH];
        if maps_only {
            if path == b"gfx/palette.lmp" {
                path = b"gfx/quakepal.lmp";
            } else if native && path == b"progs.dat" {
                path = b"quake/progs.dat";
            } else if path == b"gfx.wad"
                || (path.starts_with(b"gfx/") && path.ends_with(b".lmp"))
                || (quake == FS_QUAKE_MAPS && FS_QUAKE_MAPS_MODELS.contains(&path))
            {
                // The Quake status bar's art (sbar_quake.c), under private
                // names so it can never stand in for Hexen II's gfx.wad or
                // menu pictures.  Any mode with the PAK mounted may draw it.
                // And the maps mode's boss models, under the same prefix.
                private[..6].copy_from_slice(b"quake/");
                private[6..6 + path.len()].copy_from_slice(path);
                path = &private[..6 + path.len()];
            } else {
                let bsp = path.starts_with(b"maps/") && path.ends_with(b".bsp");
                let model = path.starts_with(b"progs/")
                    && (path.ends_with(b".mdl") || path.ends_with(b".spr"));
                let sound = path.starts_with(b"sound/") && path.ends_with(b".wav");
                let key_sound = quake == FS_QUAKE_MAPS && FS_QUAKE_MAPS_SOUNDS.contains(&path);
                if !bsp && !key_sound && !(native && (model || sound)) {
                    continue;
                }
            }
        }
        let filepos = little_long(info[n].filepos);
        let filelen = little_long(info[n].filelen);
        if filepos < 0 || filelen < 0 || filepos as i64 + filelen as i64 > paksize as i64 {
            CON_Printf(
                PRINT_TERMONLY,
                c"WARNING: %s: entry %.*s lies outside the packfile, skipped\n".as_ptr(),
                packfile,
                namelen as c_int,
                name.as_ptr(),
            );
            continue;
        }
        let dst = newfiles.add(numfiles as usize);
        core::ptr::copy_nonoverlapping(path.as_ptr().cast(), (*dst).name.as_mut_ptr(), path.len());
        (*dst).name[path.len()] = 0;
        (*dst).filepos = filepos;
        (*dst).filelen = filelen;
        let key = hash_generate_key_string(&mut (*pack).hash, (*dst).name.as_ptr(), 0);
        Hash_Add(&mut (*pack).hash, key, numfiles);
        numfiles += 1;
    }

    if numfiles == 0 {
        sys_print1(
            c"WARNING: %s has no usable files, ignored\n".as_ptr(),
            packfile,
        );
        Hash_Free(&mut (*pack).hash);
        Z_Free(pack.cast::<c_void>());
        free(newfiles.cast::<c_void>());
        fclose(packhandle);
        return core::ptr::null_mut();
    }

    qerr_strlcpy(
        c"FS_LoadPackFile".as_ptr(),
        611,
        (*pack).filename.as_mut_ptr(),
        packfile,
        MAX_OSPATH,
    );
    (*pack).handle = packhandle;
    (*pack).numfiles = numfiles;
    (*pack).files = newfiles;

    if let Some(flags) = preview {
        *flags |= check_known_paks(c"portals".as_ptr(), paknum, numpackfiles, crc);
    } else {
        gameflags |= if base_fs != 0 {
            check_known_paks((&raw const fs_gamedir_nopath).cast(), paknum, numpackfiles, crc)
        } else {
            GAME_MODIFIED
        };
        fs_report_pack(packfile, numfiles, false);
    }
    pack
}

/// `FS_LoadZipFile` -- mount a .pk3/.zip as a searchpath entry.  Returns NULL
/// on anything malformed: these are optional content, so a bad archive costs a
/// warning rather than a Sys_Error.
unsafe fn fs_load_zip_file(zipfile: *const c_char, base_fs: c_int, preview: Option<&mut c_uint>) -> *mut ZipPackC {
    let handle = fs_fopen(zipfile, c"rb".as_ptr());
    if handle.is_null() {
        return core::ptr::null_mut();
    }

    if fseek(handle, 0, SEEK_END) != 0 {
        fclose(handle);
        return core::ptr::null_mut();
    }
    let filesize = ftell(handle);
    if filesize <= 0 {
        fclose(handle);
        return core::ptr::null_mut();
    }

    let zip = Z_Malloc(core::mem::size_of::<ZipPackC>() as c_int, Z_MAINZONE).cast::<ZipPackC>();
    memset(zip.cast::<c_void>(), 0, core::mem::size_of::<ZipPackC>());
    (*zip).handle = handle;
    (*zip).archive.m_pRead = Some(fs_zip_read);
    (*zip).archive.m_pIO_opaque = handle;

    if mz_zip_reader_init(&mut (*zip).archive, filesize as u64, 0) == 0 {
        sys_print1(
            c"WARNING: %s is not a valid zip archive, ignored\n".as_ptr(),
            zipfile,
        );
        Z_Free(zip.cast::<c_void>());
        fclose(handle);
        return core::ptr::null_mut();
    }

    // mz_zip_reader_get_num_files() sits inside a block Ironwail disabled;
    // m_total_files is the public field it would have returned.
    let numentries = (*zip).archive.m_total_files;
    if numentries == 0 {
        sys_print1(c"WARNING: %s has no files, ignored\n".as_ptr(), zipfile);
        mz_zip_reader_end(&mut (*zip).archive);
        Z_Free(zip.cast::<c_void>());
        fclose(handle);
        return core::ptr::null_mut();
    }
    if numentries > MAX_FILES_IN_ZIP as u32 {
        sys_print_zipfiles(
            c"WARNING: %s has %u files (max. allowed is %i), ignored\n".as_ptr(),
            zipfile,
            numentries,
            MAX_FILES_IN_ZIP,
        );
        mz_zip_reader_end(&mut (*zip).archive);
        Z_Free(zip.cast::<c_void>());
        fclose(handle);
        return core::ptr::null_mut();
    }

    // malloc, NOT Z_Malloc: MAX_FILES_IN_ZIP entries is 4.75 MB against a
    // fixed 2 MB zone, and the searchpath holds every mounted archive at once.
    let newfiles = malloc(numentries as usize * core::mem::size_of::<ZipFilesC>()).cast::<ZipFilesC>();
    if newfiles.is_null() {
        Sys_Error(
            c"%s: out of memory for %u zip entries".as_ptr(),
            c"FS_LoadZipFile".as_ptr(),
            numentries,
        );
    }

    // smallest power of two that covers the entry count, floor of 16
    let mut hashsize: c_int = 16;
    while (hashsize as u32) < numentries {
        hashsize <<= 1;
    }
    Hash_Allocate(&mut (*zip).hash, hashsize);

    let mut numfiles: c_int = 0;
    let mut i: u32 = 0;
    while i < numentries {
        let mut stat: MzZipArchiveFileStat = core::mem::zeroed();

        if mz_zip_reader_file_stat(&mut (*zip).archive, i, &mut stat) == 0 {
            i += 1;
            continue;
        }
        if stat.m_is_directory != 0 {
            i += 1;
            continue;
        }
        if stat.m_is_supported == 0 {
            // encrypted, or a compression method miniz cannot decode
            sys_print2s(
                c"WARNING: %s: unsupported entry %s, skipped\n".as_ptr(),
                zipfile,
                stat.m_filename.as_ptr(),
            );
            i += 1;
            continue;
        }
        if stat.m_uncomp_size > 0x7fff_ffffu64 {
            sys_print2s(
                c"WARNING: %s: entry %s too large, skipped\n".as_ptr(),
                zipfile,
                stat.m_filename.as_ptr(),
            );
            i += 1;
            continue;
        }
        if stat.m_method != 0 && stat.m_uncomp_size > MAX_ZIP_INFLATE as u64 {
            let mb = ((stat.m_uncomp_size + (1 << 20) - 1) >> 20) as c_uint;
            let limit = (MAX_ZIP_INFLATE >> 20) as c_uint;
            CON_Printf(
                PRINT_TERMONLY,
                c"WARNING: %s: deflated entry %s inflates to %u MB, over the %u MB limit -- skipped\n"
                    .as_ptr(),
                zipfile,
                stat.m_filename.as_ptr(),
                mb,
                limit,
            );
            i += 1;
            continue;
        }
        if strlen(stat.m_filename.as_ptr()) >= MAX_QPATH {
            sys_print2s(
                c"WARNING: %s: entry name too long, skipped: %s\n".as_ptr(),
                zipfile,
                stat.m_filename.as_ptr(),
            );
            i += 1;
            continue;
        }

        let entry = newfiles.add(numfiles as usize);
        q_strlcpy((*entry).name.as_mut_ptr(), stat.m_filename.as_ptr(), MAX_QPATH);
        (*entry).index = i;
        (*entry).filelen = stat.m_uncomp_size as c_int;
        // STORED entries get a real offset resolved on first open; anything
        // else is flagged as needing inflation.  -1 means "not yet resolved".
        (*entry).filepos = if stat.m_method == 0 { -1 } else { -2 };

        let key = hash_generate_key_string(&mut (*zip).hash, (*entry).name.as_ptr(), 0);
        Hash_Add(&mut (*zip).hash, key, numfiles);
        numfiles += 1;
        i += 1;
    }

    if numfiles == 0 {
        sys_print1(
            c"WARNING: %s has no usable files, ignored\n".as_ptr(),
            zipfile,
        );
        Hash_Free(&mut (*zip).hash);
        free(newfiles.cast::<c_void>());
        mz_zip_reader_end(&mut (*zip).archive);
        Z_Free(zip.cast::<c_void>());
        fclose(handle);
        return core::ptr::null_mut();
    }

    q_strlcpy((*zip).filename.as_mut_ptr(), zipfile, MAX_OSPATH);
    (*zip).numfiles = numfiles;
    (*zip).files = newfiles;

    // Modified unless it is a whole Raven pak repacked: marks matched AND the
    // pak's member count, as check_known_paks reads numfiles and the CRC.  The
    // demo needs that to run as a pk3 at all (#130).
    let mut whole = false;
    if let Some(flags) = preview {
        *flags |= check_known_zip(c"portals".as_ptr(), zip, &mut whole);
    } else {
        if base_fs != 0 {
            gameflags |= check_known_zip((&raw const fs_gamedir_nopath).cast(), zip, &mut whole);
        }
        if !whole {
            gameflags |= GAME_MODIFIED;
        }
        fs_report_pack(zipfile, numfiles, true);
    }
    zip
}

/// `FS_ZipReadEntry` -- inflate a DEFLATED entry into a caller buffer, which
/// must hold `entry->filelen` bytes.
unsafe fn fs_zip_read_entry(zip: *mut ZipPackC, entry: *const ZipFilesC, buf: *mut c_void) -> c_int {
    if (*entry).filelen == 0 {
        return 1; // nothing to do; an empty entry is not an error
    }
    if mz_zip_reader_extract_to_mem(
        &mut (*zip).archive,
        (*entry).index,
        buf,
        (*entry).filelen as usize,
        0,
    ) != 0
    {
        1
    } else {
        0
    }
}

/// `FS_UnwindSearchpaths` -- pop and free every searchpath entry above
/// `mark`, leaving `fs_searchpaths` at `mark`.  Centralised because of
/// `fs_portals_path_id`: an id that outlives the entries it names would hand
/// PR_ShouldSubstituteProgs a stale answer (uhexen2-5vb6).
unsafe fn fs_unwind_searchpaths(mark: *mut SearchPathC, verbose: c_int) {
    // The searchpaths change: an open lookup batch starts over (#1225).
    FS_LookupBatchInvalidate();
    while FS_SEARCHPATHS != mark {
        if !(*FS_SEARCHPATHS).pack.is_null() {
            if verbose != 0 {
                CON_Printf(
                    fs_detail_flags(),
                    c"Removed packfile %s\n".as_ptr(),
                    (*(*FS_SEARCHPATHS).pack).filename.as_ptr(),
                );
            }
            fs_free_pack((*FS_SEARCHPATHS).pack);
        } else if !(*FS_SEARCHPATHS).zip.is_null() {
            if verbose != 0 {
                CON_Printf(
                    fs_detail_flags(),
                    c"Removed archive %s\n".as_ptr(),
                    (*(*FS_SEARCHPATHS).zip).filename.as_ptr(),
                );
            }
            fs_free_zip((*FS_SEARCHPATHS).zip);
        } else if verbose != 0 {
            CON_Printf(
                fs_detail_flags(),
                c"Removed path %s\n".as_ptr(),
                (*FS_SEARCHPATHS).filename.as_ptr(),
            );
        }
        if FS_PORTALS_PATH_ID != 0 && (*FS_SEARCHPATHS).path_id == FS_PORTALS_PATH_ID {
            FS_PORTALS_PATH_ID = 0;
        }
        let next = (*FS_SEARCHPATHS).next;
        Z_Free(FS_SEARCHPATHS.cast::<c_void>());
        FS_SEARCHPATHS = next;
    }
}

#[cfg(feature = "crc")]
use crate::crc::{CRC_Init, CRC_ProcessByte};
#[cfg(not(feature = "crc"))]
extern "C" {
    fn CRC_Init(crc: *mut u16);
    fn CRC_ProcessByte(crc: *mut u16, b: u8);
}
use crate::hashindex::{Hash_Add, Hash_Allocate, Hash_Free};
use crate::zone::{Z_Free, Z_Malloc};

/// `Z_MAINZONE` from engine/h2shared/zone.h.
const Z_MAINZONE: c_int = 1 << 0;

// ==== PORT CONTINUES ====
