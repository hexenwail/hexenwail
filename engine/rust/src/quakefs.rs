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
// 1. Per-target archives distinguish client commands, integrated networking
//    and the HexenWorld server at compile time.
//
// 2. Six globals are exported and read by C outside this file:
//    fs_gamedir_nopath, gameflags, fs_filesize, file_from_pak, oem and
//    registered. Rust owns the same storage on native and wasm32.
//
// 3. pack_t and zippack_t embed a hashindex_t by value, so this module uses
//    the hashindex port's HashIndexC layout rather than restating it, and the
//    hashindex/cache_user_t types come from the ports that own them.
//
// The C's statement order is the contract and is kept literally: the search
// path is built in the order FS_Init builds it, Host_Game_f unwinds to
// fs_base_nomp_searchpaths rather than fs_base_searchpaths (uhexen2-5vb6), and
// the DEVELOPER-only diagnostics keep their text.

#![deny(unsafe_op_in_unsafe_fn)]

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
pub(crate) const GAME_PORTALS: c_uint = 1 << 7;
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
pub(crate) const FS_ENT_FILE: c_int = 1 << 0;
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

use crate::fs_bases::{MAKEPATH_BASEDIR, MAKEPATH_GAMEDIR, MAKEPATH_USERBASE, MAKEPATH_USERDIR};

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

#[path = "fs_handle.rs"]
mod fs_handle;
pub use fs_handle::{CFile, FSHandleC};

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
 *--------------------------------------------------------------------------*/

/// `char fs_gamedir_nopath[MAX_QPATH]` -- the current gamedir's name.
#[no_mangle]
pub static mut fs_gamedir_nopath: [c_char; MAX_QPATH] = [0; MAX_QPATH];

/// `unsigned int gameflags` -- which editions' data was found at startup.
#[no_mangle]
pub static mut gameflags: c_uint = 0;

/// `long fs_filesize` -- the size of the last file opened through the FS API.
#[no_mangle]
pub static mut fs_filesize: c_long = 0;

/// `int file_from_pak` -- whether the last file opened came from a pak.
#[no_mangle]
pub static mut file_from_pak: c_int = 0;

/// `cvar_t oem = {"oem", "0", CVAR_ROM}` -- registered by FS_Init.
#[no_mangle]
pub static mut oem: CvarC = CvarC::new(c"oem", c"0", CVAR_ROM);

/// `cvar_t registered = {"registered", "0", CVAR_ROM}` -- registered by
/// FS_Init.
#[no_mangle]
pub static mut registered: CvarC = CvarC::new(c"registered", c"0", CVAR_ROM);

//============================================================================
// Lookup policy. Only the adapter knows how to read a link, an archive's
// variable-length directory or a name in the initialized prefix of a C field.
//============================================================================

mod lookup {
    #![forbid(unsafe_code)]

    use core::ffi::{c_char, c_int, c_uint};

    /// Hash_GenerateKeyString (hashindex.h). Fold ASCII before widening via
    /// the target's C char: on signed-char targets high bytes contribute a
    /// negative term. The C accumulator has int width even on LP64.
    pub(super) fn key(name: &[u8], mask: c_int, case_sensitive: bool) -> c_int {
        let mut hash: c_int = 0;
        for (i, &byte) in name.iter().enumerate() {
            let c = if case_sensitive { byte } else { byte.to_ascii_lowercase() };
            let weight = (i as c_int).wrapping_add(119);
            hash = hash.wrapping_add((c as c_char as c_int).wrapping_mul(weight));
        }
        hash & mask
    }

    /// Head insertion gives later entries precedence. Only the first `count`
    /// directory slots are initialized, even when the hash is much larger.
    pub(super) fn member(
        mut index: c_int,
        links: &[c_int],
        count: usize,
        matches: impl Fn(usize) -> bool,
    ) -> Option<usize> {
        for _ in 0..count {
            let i = index as usize;
            if i >= count {
                break; // includes the -1 sentinel
            }
            if matches(i) {
                return Some(i);
            }
            index = links[i];
        }
        None
    }

    pub(super) fn contains_dir<'a>(
        dir: &[u8],
        mut names: impl Iterator<Item = &'a [u8]>,
    ) -> bool {
        let len = dir.len();
        names.any(|name| {
            name.get(len) == Some(&b'/') && name[..len].eq_ignore_ascii_case(dir)
        })
    }

    pub(super) enum Source<P, Z, D> {
        Pak(P),
        Zip(Z),
        Directory(D),
    }

    pub(super) enum Scope {
        All,
        Archives,
        PakId(c_uint),
    }

    /// Do not advance a live list before a probe, or after the first hit.
    /// The ID-specific API searches PAKs only, not PK3s.
    pub(super) fn search<P, Z, D, T>(
        paths: impl Iterator<Item = (c_uint, Source<P, Z, D>)>,
        scope: Scope,
        mut probe: impl FnMut(c_uint, Source<P, Z, D>) -> Option<T>,
    ) -> Option<T> {
        for (id, source) in paths {
            match (&scope, &source) {
                (Scope::Archives, Source::Directory(_)) => continue,
                (Scope::PakId(want), Source::Pak(_)) if id == *want => {}
                (Scope::PakId(_), _) => continue,
                _ => {}
            }
            if let Some(hit) = probe(id, source) {
                return Some(hit);
            }
        }
        None
    }

    pub(super) fn music_path(leaf: &[u8], rel: &mut [u8]) -> bool {
        if leaf.len() + 7 >= rel.len() {
            return false;
        }
        rel[..6].copy_from_slice(b"music/");
        rel[6..6 + leaf.len()].copy_from_slice(leaf);
        rel[6 + leaf.len()] = 0;
        true
    }

    pub(super) fn parent(path: &mut [c_char]) {
        let slash = path.iter().rposition(|&c| c == b'/' as c_char || c == b'\\' as c_char);
        path[slash.unwrap_or(0)] = 0;
    }
}

/// # Safety
/// `hi` points to a live hash index; `string` is a readable C string.
#[inline]
unsafe fn hash_generate_key_string(
    hi: *mut HashIndexC,
    string: *const c_char,
    case_sensitive: c_int,
) -> c_int {
    // SAFETY: both inputs are live and immutable for this calculation.
    let (name, mask) = unsafe { (CStr::from_ptr(string), (*hi).hash_mask) };
    lookup::key(name.to_bytes(), mask, case_sensitive != 0)
}

/// # Safety
/// `hi` is a live Hash_Allocate table for `numfiles` initialized entries.
/// `filename` and each `name_at(i)` for i in 0..numfiles are C strings;
/// fetching a name must neither mutate nor invalidate the table or strings.
unsafe fn archive_index(
    hi: *mut HashIndexC,
    filename: *const c_char,
    numfiles: c_int,
    name_at: impl Fn(usize) -> *const c_char,
) -> Option<usize> {
    // SAFETY: the loader allocates and initializes both arrays to hash_size,
    // sets the mask to hash_size - 1 and never resizes a mounted table.
    let (head, links) = unsafe {
        let key = hash_generate_key_string(hi, filename, 0);
        let links = core::slice::from_raw_parts((*hi).index_chain, (*hi).hash_size as usize);
        (*(*hi).hash.add(key as usize), links)
    };
    lookup::member(head, links, numfiles as usize, |i| {
        let name = name_at(i);
        // SAFETY: member bounds i by numfiles. Both names are terminated;
        // q_strcasecmp only reads them and cannot call back into the engine.
        unsafe { q_strcasecmp(name, filename) == 0 }
    })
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
    // On Windows, Sys_fopen converts the UTF-8 path for the wide CRT (#647).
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
use crate::print_flags::PRINT_TERMONLY;
/// `Con_Infof(SYS, ...)`: safe, non-notifying, included in the system report.
const PRINT_SYS: c_uint = 4 | 8 | (1 << 8);

/// `LittleLong` from common/q_endian.h -- the identity on a little-endian
/// host, `LongSwap` on a big-endian one, so it is a property of the bytes read
/// rather than of the field holding them, exactly as wad.rs records.
#[forbid(unsafe_code)]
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
use crate::print_flags::PRINT_DEVEL;

/// `get_fs_buffer` -- four rotating 1024-byte buffers, so a caller may hold
/// two paths at once (the C comment on FS_MakePath's callers relies on it).
static mut FS_BUFFERS: [[c_char; FS_BUFFERLEN]; FS_NUM_BUFFS] = [[0; FS_BUFFERLEN]; FS_NUM_BUFFS];
static mut FS_BUFFER_IDX: c_int = 0;

/// # Safety
/// Only the filesystem thread may rotate the buffers. No references to the
/// next slot may remain live when it is reused.
unsafe fn get_fs_buffer() -> *mut c_char {
    // SAFETY: serialized access to the ring counter.
    let index = paths::next_buffer(unsafe { FS_BUFFER_IDX });
    // SAFETY: the masked index is in the ring. Take only a raw pointer to
    // this slot; callers can still be using paths in the other slots.
    unsafe {
        FS_BUFFER_IDX = index;
        (&raw mut FS_BUFFERS).cast::<[c_char; FS_BUFFERLEN]>().add(index as usize).cast()
    }
}

/// `IS_DIR_SEPARATOR` from common/filenames.h -- '\\' counts only on Windows.
#[forbid(unsafe_code)]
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
#[forbid(unsafe_code)]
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

mod paths {
    #![forbid(unsafe_code)]

    use super::{c_int, dir_separator_char, FS_NUM_BUFFS, MAKEPATH_GAMEDIR, MAKEPATH_USERDIR};
    use core::mem::MaybeUninit;

    pub(super) fn next_buffer(index: c_int) -> c_int {
        (index + 1) & (FS_NUM_BUFFS as c_int - 1)
    }

    /// Mirror strlcpy/strlcat, including the truncated prefix on failure.
    /// The caller may supply fresh, uninitialized C storage.
    pub(super) fn make(base: &[u8], path: &[u8], buf: &mut [MaybeUninit<u8>]) -> bool {
        let Some(capacity) = buf.len().checked_sub(1) else {
            return false;
        };
        let mut len = base.len().min(capacity);
        for (dst, &byte) in buf[..len].iter_mut().zip(base) {
            dst.write(byte);
        }
        if len == capacity {
            buf[len].write(0);
            return false;
        }
        // C tests buf[len] (the terminator), not buf[len-1]. Even a base
        // already ending in a separator gets another one.
        if !base.is_empty() {
            buf[len].write(dir_separator_char() as u8);
            len += 1;
        }
        let copied = path.len().min(capacity - len);
        for (dst, &byte) in buf[len..len + copied].iter_mut().zip(path) {
            dst.write(byte);
        }
        buf[len + copied].write(0);
        copied == path.len()
    }

    pub(super) fn in_gamedir(probe: impl FnMut(c_int) -> bool) -> bool {
        [MAKEPATH_USERDIR, MAKEPATH_GAMEDIR].into_iter().any(probe)
    }
}

/// # Safety
/// The selected engine directory and `path` must be live C strings.
/// `buf` must be exclusively writable for `siz` bytes and disjoint from
/// those strings; `error`, if non-null, must be a separate writable int.
/// Calls are serialized with engine directory changes.
unsafe fn do_MakePath(
    base: c_int,
    error: *mut c_int,
    buf: *mut c_char,
    siz: usize,
    path: *const c_char,
) {
    let root = match base {
        MAKEPATH_USERDIR => (&raw const FS_USERDIR).cast::<c_char>(),
        MAKEPATH_GAMEDIR => (&raw const FS_GAMEDIR).cast::<c_char>(),
        // SAFETY: Sys_Init installed the host parameters and both roots.
        MAKEPATH_USERBASE => unsafe { (*host_parms).userdir },
        // SAFETY: directory changes are excluded during this operation.
        MAKEPATH_BASEDIR => unsafe { fs_basedir_ptr() },
        // SAFETY: the literal argument matches the diagnostic's %s.
        _ => unsafe { Sys_Error(c"%s: Bad FS_BASE".as_ptr(), c"init_MakePath".as_ptr()) },
    };

    let fits = if siz == 0 {
        false
    } else {
        // SAFETY: the two terminated inputs do not overlap the caller's
        // writable range. No borrow survives the call to the pure builder.
        let (base, tail, dst) = unsafe {
            (CStr::from_ptr(root), CStr::from_ptr(path), core::slice::from_raw_parts_mut(buf.cast(), siz))
        };
        paths::make(base.to_bytes(), tail.to_bytes(), dst)
    };
    if !error.is_null() {
        // SAFETY: the caller provided a separate output int.
        unsafe { *error = (!fits) as c_int };
    }
    if !fits {
        // SAFETY: the literal argument matches the diagnostic's %s.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"%s: overflow (string truncated)\n".as_ptr(),
                c"do_MakePath".as_ptr(),
            );
        }
    }
}

/// `FS_MakePath` -- into the next of the four rotating buffers.
///
/// # Safety
/// Call on the filesystem thread with the selected base initialized, `path`
/// a C string outside the next slot, and `error` null or separately writable.
/// The returned string lasts only until the fourth subsequent rotation.
#[no_mangle]
pub unsafe extern "C" fn FS_MakePath(
    base: c_int,
    error: *mut c_int,
    path: *const c_char,
) -> *mut c_char {
    // SAFETY: the caller permits reuse of the next ring slot.
    let buf = unsafe { get_fs_buffer() };
    // SAFETY: this slot has FS_BUFFERLEN bytes, distinct from both inputs.
    unsafe { do_MakePath(base, error, buf, FS_BUFFERLEN, path) };
    buf
}

/// `FS_MakePath_BUF` -- into the caller's buffer.
///
/// # Safety
/// Call on the filesystem thread with the selected base initialized. `path`
/// is a C string; `buf` is writable for `siz` bytes (may be null at zero),
/// `error` is null or writable, and neither output overlaps another argument
/// or the base directory.
#[no_mangle]
pub unsafe extern "C" fn FS_MakePath_BUF(
    base: c_int,
    error: *mut c_int,
    buf: *mut c_char,
    siz: usize,
    path: *const c_char,
) -> *mut c_char {
    // SAFETY: the caller supplies the directory, string and output contracts.
    unsafe { do_MakePath(base, error, buf, siz, path) };
    buf
}

/// `FSERR_MakePath_BUF` -- `do_MakePath` but fatal on overflow, with the C's
/// caller/line in the message.
///
/// # Safety
/// Same directory and buffer requirements as FS_MakePath_BUF; `caller` must
/// also remain a valid C string through any overflow diagnostic.
unsafe fn fserr_make_path_buf(
    caller: *const c_char,
    linenum: c_int,
    base: c_int,
    buf: *mut c_char,
    siz: usize,
    path: *const c_char,
) -> *mut c_char {
    let mut err: c_int = 0;
    // SAFETY: err is a distinct local and the other arguments are forwarded.
    unsafe { do_MakePath(base, &mut err, buf, siz, path) };

    if err != 0 {
        // SAFETY: caller is terminated and linenum matches %d.
        unsafe { Sys_Error(c"%s: %d: string buffer overflow!".as_ptr(), caller, linenum) };
    }
    buf
}

#[cfg(feature = "strlcat")]
use crate::strlcat::q_strlcat;
#[cfg(not(feature = "strlcat"))]
extern "C" {
    fn q_strlcat(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}

extern "C" {
    /// engine/hexen2/host.h -- set by Sys_Init before anything builds a path.
    static host_parms: *mut crate::host_args::QuakeParmsC;
}

/// The path builders read the C's own `static const char *fs_basedir` through
/// this, so there is one place that knows how it is spelled.
///
/// # Safety
/// The filesystem thread must serialize this read with base directory
/// changes; use the returned pointer only while the directory is live.
#[inline]
unsafe fn fs_basedir_ptr() -> *const c_char {
    let slot = &raw const FS_BASEDIR;
    // SAFETY: the engine owns and serializes this pointer slot.
    unsafe { slot.read() }
}

#[cfg(not(windows))]
#[path = "case_cache.rs"]
mod case_cache;

use crate::lookup_batch::FS_LookupBatchInvalidate;

//============================================================================
// the file syscall layer
//============================================================================
// `DO_USERDIRS` from engine/h2shared/h2config.h:57, disabled by sys.h:91 for
// Windows, OS/2 and Emscripten -- the web client gets one persistence root, so
// a separate userdir would put config.cfg and the savegames nowhere.  The
// cfg below is that same platform test, not merely a Windows one.
#[forbid(unsafe_code)]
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

use lookup::{Scope, Source};
type LookupSource = Source<*mut PackC, *mut ZipPackC, *const c_char>;

/// # Safety
/// `head` is null or the start of the engine's live search list. Probes
/// must leave the current node and remaining list live if they miss.
unsafe fn search_paths<T>(
    head: *mut SearchPathC,
    scope: Scope,
    probe: impl FnMut(c_uint, LookupSource) -> Option<T>,
) -> Option<T> {
    let mut link = &raw const head;
    let paths = core::iter::from_fn(|| {
        // SAFETY: link points to the local head or to the previous live
        // node's next field. Read it *after* the preceding probe.
        let node = unsafe { *link };
        if node.is_null() {
            return None;
        }
        // SAFETY: this engine-owned node remains live for the probe. Keep
        // only raw pointers, never a borrow across an I/O or cache call.
        let (id, pak, zip, dir) = unsafe {
            link = &raw const (*node).next;
            ((*node).path_id, (*node).pack, (*node).zip, (&raw const (*node).filename).cast())
        };
        let source = if !pak.is_null() {
            Source::Pak(pak)
        } else if !zip.is_null() {
            Source::Zip(zip)
        } else {
            Source::Directory(dir)
        };
        Some((id, source))
    });
    lookup::search(paths, scope, probe)
}

/// Try the literal OS path before the non-Windows case-insensitive fallback.
/// Only directory existence queries suppress a truncated path outright.
///
/// # Safety
/// `base` and `name` are live C strings disjoint from the writable MAX_OSPATH
/// buffer `out`. On the filesystem thread, `probe` may inspect the resulting
/// C string but must not retain a borrow into the buffer or change the roots.
unsafe fn probe_loose<T>(
    base: *const c_char,
    name: *const c_char,
    out: *mut c_char,
    require_fit: bool,
    mut probe: impl FnMut(*const c_char) -> Option<T>,
) -> Option<T> {
    // SAFETY: both strings match %s and the output has MAX_OSPATH bytes.
    let len = unsafe { q_snprintf(out, MAX_OSPATH, c"%s/%s".as_ptr(), base, name) };
    if require_fit && len >= MAX_OSPATH as c_int {
        return None;
    }
    let hit = probe(out);
    #[cfg(not(windows))]
    // SAFETY: the same disjoint inputs and output are valid for the resolver.
    if hit.is_none() && unsafe { case_cache::resolve(base, name, out) } {
        return probe(out);
    }
    hit
}

/// # Safety
/// `zip` owns `entry` and a live miniz reader. The filesystem thread has
/// exclusive access to the reader and cached offset until this returns.
unsafe fn zip_position(zip: *mut ZipPackC, entry: *mut ZipFilesC) -> c_int {
    // SAFETY: entry is a populated member of the mounted ZIP directory.
    let pos = unsafe { (*entry).filepos };
    if pos != -1 {
        return pos;
    }
    // SAFETY: all fields of the C stat record are integers or char arrays.
    let mut st: MzZipArchiveFileStat = unsafe { core::mem::zeroed() };
    // SAFETY: miniz initialized this archive; the loader kept its member
    // index. No reference into the mount spans the reader callback.
    let ok = unsafe {
        mz_zip_reader_file_stat(&raw mut (*zip).archive, (*entry).index, &mut st)
    };
    let pos = if ok != 0 {
        // SAFETY: the reader still owns its open FILE and supplied the offset.
        unsafe { fs_zip_data_offset(zip, st.m_local_header_ofs) }
    } else {
        -2
    };
    // Demote unreadable STORED headers to the inflate path.
    let pos = if pos < 0 { -2 } else { pos };
    // SAFETY: this thread owns the cached offset in the live entry.
    unsafe { (*entry).filepos = pos };
    pos
}

/// # Safety
/// `source` is a live mount for the duration of the lookup, `filename` a
/// C string, `ospath` a private MAX_OSPATH scratch buffer for loose lookups,
/// and `file`/`path_id` null or separate writable outputs. Only the engine
/// thread may access the filesystem globals or the mount during the probe.
unsafe fn open_mount(
    source: LookupSource,
    id: c_uint,
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
    ospath: *mut c_char,
) -> Option<c_long> {
    enum Backing {
        Loose,
        Pak(c_int),
        Zip(*mut ZipPackC, *mut ZipFilesC),
    }
    let (path, len, backing) = match source {
        Source::Pak(pak) => {
            // SAFETY: the mounted PAK owns this hash and its dense, terminated
            // names. archive_index only requests entries below numfiles.
            let entry = unsafe {
                let files = (*pak).files;
                let i = archive_index(&raw mut (*pak).hash, filename, (*pak).numfiles, |i| {
                    (&raw const (*files.add(i)).name).cast()
                })?;
                files.add(i)
            };
            // SAFETY: the hit is initialized and belongs to this live PAK.
            unsafe {
                ((&raw const (*pak).filename).cast(), (*entry).filelen as c_long, Backing::Pak((*entry).filepos))
            }
        }
        Source::Zip(zip) => {
            // SAFETY: the mounted ZIP owns the hash and terminated names;
            // archive_index only requests entries below numfiles.
            let entry = unsafe {
                let files = (*zip).files;
                let i = archive_index(&raw mut (*zip).hash, filename, (*zip).numfiles, |i| {
                    (&raw const (*files.add(i)).name).cast()
                })?;
                files.add(i)
            };
            // SAFETY: the hit is initialized and belongs to this live ZIP.
            unsafe {
                ((&raw const (*zip).filename).cast(), (*entry).filelen as c_long, Backing::Zip(zip, entry))
            }
        }
        Source::Directory(base) => {
            #[cfg(not(windows))]
            // SAFETY: both names are live; this thread owns the batch cache.
            if unsafe { case_cache::known_absent(base, filename) } {
                return None;
            }
            let stat = |path| {
                // SAFETY: probe_loose passes a terminated OS path; publish
                // each stat result before any case-cache fallback, as in C.
                let size = unsafe { Sys_filesize(path) };
                // SAFETY: this thread owns the last-lookup globals.
                unsafe { fs_filesize = size };
                (size >= 0).then_some(size)
            };
            // SAFETY: the search owns a disjoint MAX_OSPATH scratch buffer.
            let size = unsafe { probe_loose(base, filename, ospath, false, stat) }?;
            (ospath.cast_const(), size, Backing::Loose)
        }
    };

    // SAFETY: the source path is terminated and disjoint from the engine's
    // last-file buffer. Any requested path-id output belongs to the caller.
    unsafe {
        if !matches!(backing, Backing::Loose) {
            fs_filesize = len;
            file_from_pak = 1;
        }
        q_strlcpy((&raw mut FS_LASTFILE_SOURCE).cast(), path, MAX_OSPATH);
        if !path_id.is_null() {
            *path_id = id;
        }
    }
    if file.is_null() {
        return Some(len); // existence checks never resolve a STORED offset
    }
    let offset = match backing {
        Backing::Loose => None,
        Backing::Pak(pos) => Some(pos),
        Backing::Zip(zip, entry) => {
            // SAFETY: entry is the initialized hit in this mounted ZIP.
            let pos = unsafe { zip_position(zip, entry) };
            if pos < 0 {
                // SAFETY: a deflated member has no FILE. Keep the engine's
                // live mount and entry for the immediate load/handle read.
                unsafe {
                    *file = core::ptr::null_mut();
                    FS_LASTZIP = zip;
                    FS_LASTZIPENTRY = entry;
                }
                return Some(len);
            }
            Some(pos)
        }
    };
    // SAFETY: the source path and mode are terminated, file is writable.
    let stream = unsafe { fs_fopen(path, c"rb".as_ptr()) };
    // SAFETY: file was checked above and is the caller's writable FILE slot.
    unsafe { *file = stream };
    if stream.is_null() {
        // SAFETY: path remains valid through this fatal %s diagnostic.
        unsafe { Sys_Error(c"Couldn't reopen %s".as_ptr(), path) };
    }
    if let Some(pos) = offset {
        // SAFETY: this is the newly opened archive stream.
        unsafe { fseek(stream, pos as c_long, SEEK_SET) };
    }
    Some(len)
}

/// `FS_OpenFile_Internal` -- the search shared by opens, existence checks
/// and handle opens. `paks_only` skips directories hiding an archive copy.
///
/// # Safety
/// Run on the filesystem thread with a live search list (or null), a
/// terminated filename, and separate writable or null output pointers.
/// The mounts and inputs must remain live through the probes.
unsafe fn fs_open_file_internal(
    search: *mut SearchPathC,
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
    silent: c_int,
    paks_only: c_int,
) -> c_long {
    // SAFETY: serialized engine lookup; retire any previous deflated hit
    // before looking for a new one.
    unsafe {
        file_from_pak = 0;
        FS_LASTZIP = core::ptr::null_mut();
        FS_LASTZIPENTRY = core::ptr::null();
    }

    // SAFETY: the engine owns the active mode; forward the same live name
    // and optional output slots to the private music lookup.
    if paks_only == 0 && unsafe { FS_QUAKE_MODE } != FS_QUAKE_NONE {
        let found = unsafe { fs_quake_music_open(filename, file, path_id) };
        if found >= 0 {
            return found;
        }
    }

    let mut ospath = [0 as c_char; MAX_OSPATH];
    let scope = if paks_only == 0 { Scope::All } else { Scope::Archives };
    let probe = |id, source| {
        // SAFETY: search_paths lends a live mount. The scratch path is
        // private to this search and the caller supplies the output slots.
        unsafe { open_mount(source, id, filename, file, path_id, ospath.as_mut_ptr()) }
    };
    // SAFETY: the caller keeps this list live; misses cannot unload a mount.
    if let Some(len) = unsafe { search_paths(search, scope, probe) } {
        return len;
    }

    // SAFETY: the engine thread owns the initialized developer cvar.
    if silent == 0 && unsafe { developer.integer } >= 1 {
        // SAFETY: both arguments to %s are terminated through the call.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"%s: can't find %s\n".as_ptr(),
                c"FS_OpenFile_Internal".as_ptr(),
                filename,
            );
        }
    }

    // SAFETY: after any diagnostic, publish the miss to the caller's
    // optional FILE slot and the engine-owned last-lookup state.
    unsafe {
        if !file.is_null() {
            *file = core::ptr::null_mut();
        }
        fs_filesize = -1;
        FS_LASTFILE_SOURCE[0] = 0;
        fs_filesize
    }
}

/// `FS_LastFileSource` -- the OS path of the entry that satisfied the most
/// recent lookup, empty after a failed one.
#[no_mangle]
pub extern "C" fn FS_LastFileSource() -> *const c_char {
    (&raw const FS_LASTFILE_SOURCE).cast::<c_char>()
}

/// `FS_OpenFile`
///
/// # Safety
/// Use the initialized filesystem on its engine thread. `filename` must be
/// a live C string; non-null outputs must be writable and disjoint. The
/// caller owns any returned FILE and must close it.
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFile(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    // SAFETY: this thread owns the mounted list.
    let head = unsafe { FS_SEARCHPATHS };
    // SAFETY: forward the caller's live name and optional output slots.
    unsafe { fs_open_file_internal(head, filename, file, path_id, 0, 0) }
}

/// `FS_OpenFileInPak` -- pak members only, and silent because both callers
/// report the miss themselves.
///
/// # Safety
/// Same engine-thread, name, output and stream ownership rules as FS_OpenFile.
unsafe fn fs_open_file_in_pak(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    // SAFETY: this thread owns the mounted list.
    let head = unsafe { FS_SEARCHPATHS };
    // SAFETY: forward the caller's live name and optional output slots.
    unsafe { fs_open_file_internal(head, filename, file, path_id, 1, 1) }
}

/// `FS_OpenFile_Silent`
///
/// # Safety
/// Same engine-thread, name, output and stream ownership rules as FS_OpenFile.
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFile_Silent(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    // SAFETY: this thread owns the mounted list.
    let head = unsafe { FS_SEARCHPATHS };
    // SAFETY: forward the caller's live name and optional output slots.
    unsafe { fs_open_file_internal(head, filename, file, path_id, 1, 0) }
}

/// `FS_OpenPakFileFromPathID` -- the first pak member named `filename` among
/// the searchpaths carrying `path_id`, ignoring everything above them.  Lets
/// a caller prefer one source's copy of a name another source also has: a
/// Quake mode's sounds (path_id 0) over Hexen II's same-named ones (#997).
/// Silent; -1 with `*file` NULL when no such member exists.
///
/// # Safety
/// Run on the filesystem thread with live mounts and a terminated filename.
/// `file` must be null or independently writable; close any returned stream.
#[no_mangle]
pub unsafe extern "C" fn FS_OpenPakFileFromPathID(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: c_uint,
) -> c_long {
    if !file.is_null() {
        // SAFETY: the caller supplied a writable FILE slot.
        unsafe { *file = core::ptr::null_mut() };
    }
    let probe = |id, source| {
        // SAFETY: PakId admits only PAKs, so no loose-path scratch is used.
        // The mount is live and the name and output are caller-supplied.
        unsafe { open_mount(source, id, filename, file, core::ptr::null_mut(), core::ptr::null_mut()) }
    };
    // SAFETY: the engine thread owns this list and probing cannot unload it.
    unsafe { search_paths(FS_SEARCHPATHS, Scope::PakId(path_id), probe) }.unwrap_or(-1)
}

/// `FS_OpenFileHandle_Internal` -- `FS_OpenFile` for callers that read
/// incrementally, and the only way to read a DEFLATED archive entry, which no
/// `FILE *` can represent.
///
/// # Safety
/// As for FS_OpenFile, with an exclusive, unopened handle output instead
/// of a FILE slot. On success the caller closes it with FS_fclose.
unsafe fn fs_open_file_handle_internal(
    filename: *const c_char,
    fh: *mut FSHandleC,
    path_id: *mut c_uint,
    silent: c_int,
) -> c_long {
    // SAFETY: both public entry points require an exclusive handle and
    // reject null. Clear padding as well as fields, like the C memset.
    unsafe { fh.write_bytes(0, 1) };

    let mut f: *mut LibcFile = core::ptr::null_mut();
    // SAFETY: serialized lookup with the caller's name, optional id and a
    // local stream slot. No borrow of the handle spans the search.
    let len = unsafe { fs_open_file_internal(FS_SEARCHPATHS, filename, &mut f, path_id, silent, 0) };
    if len < 0 {
        return -1;
    }

    if !f.is_null() {
        // SAFETY: the stream just opened belongs to fh. The engine thread
        // owns the pak flag, and the handle is exclusively writable.
        unsafe {
            (*fh).file = f;
            (*fh).pak = (file_from_pak != 0) as c_int;
            (*fh).start = ftell(f);
            (*fh).length = len;
            (*fh).pos = 0;
        }
        return len;
    }

    // SAFETY: a successful non-stream hit identifies a deflated entry
    // whose nonnegative int length plus a terminator fits usize.
    let data = unsafe { malloc(len as usize + 1) }.cast::<u8>();
    // SAFETY: the caller exclusively owns the output handle.
    unsafe { (*fh).data = data };
    if data.is_null() {
        // SAFETY: both %s arguments are live C strings.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"%s: out of memory for %s\n".as_ptr(),
                c"FS_OpenFileHandle_Internal".as_ptr(),
                filename,
            );
        }
        return -1;
    }
    // SAFETY: data has len + 1 bytes. Snapshot the just-opened hit before
    // calling the reader; no references into either object survive the call.
    let (zip, entry) = unsafe {
        *data.add(len as usize) = 0;
        (FS_LASTZIP, FS_LASTZIPENTRY)
    };
    // SAFETY: this hit belongs to the live ZIP and data holds its full size.
    if unsafe { fs_zip_read_entry(zip, entry, data.cast()) } == 0 {
        // SAFETY: the live mount and caller supply the diagnostic strings.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"%s: corrupt deflate stream for %s in %s\n".as_ptr(),
                c"FS_OpenFileHandle_Internal".as_ptr(),
                filename,
                (&raw const (*zip).filename).cast::<c_char>(),
            );
        }
        // SAFETY: this failed handle still owns the malloc allocation.
        unsafe {
            free(data.cast());
            (*fh).data = core::ptr::null_mut();
        }
        return -1;
    }

    // SAFETY: start and pos were zeroed before the search. Transfer the
    // inflated payload to the caller's exclusive handle until FS_fclose.
    unsafe {
        (*fh).pak = 1;
        (*fh).length = len;
    }
    len
}

/// `FS_OpenFileHandle`
///
/// # Safety
/// Use the initialized filesystem on its engine thread. Supply a C string,
/// a null or exclusive unopened handle, and a null or separate writable id.
/// Close a successfully initialized handle with FS_fclose.
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFileHandle(
    filename: *const c_char,
    fh: *mut FSHandleC,
    path_id: *mut c_uint,
) -> c_long {
    if fh.is_null() {
        return -1;
    }
    // SAFETY: the non-null handle, name and id obey the caller contract.
    unsafe { fs_open_file_handle_internal(filename, fh, path_id, 0) }
}

/// `FS_OpenFileHandle_Silent` -- for optional content whose absence is normal.
///
/// # Safety
/// Same engine-thread, name, output and ownership rules as FS_OpenFileHandle.
#[no_mangle]
pub unsafe extern "C" fn FS_OpenFileHandle_Silent(
    filename: *const c_char,
    fh: *mut FSHandleC,
    path_id: *mut c_uint,
) -> c_long {
    if fh.is_null() {
        return -1;
    }
    // SAFETY: the non-null handle, name and id obey the caller contract.
    unsafe { fs_open_file_handle_internal(filename, fh, path_id, 1) }
}

/// `FS_FileExists`
///
/// # Safety
/// Run on the filesystem thread with live mounts, a terminated filename
/// and a null or independently writable path-id slot.
#[no_mangle]
pub unsafe extern "C" fn FS_FileExists(
    filename: *const c_char,
    path_id: *mut c_uint,
) -> c_int {
    // SAFETY: the name and id are caller-supplied; no stream is requested.
    let ret = unsafe { FS_OpenFile_Silent(filename, core::ptr::null_mut(), path_id) };
    (ret >= 0) as c_int
}

/// A loose directory or an implicit one in a PAK/PK3. Called at map load,
/// not per image: a negative answer requires scanning all archive names.
///
/// # Safety
/// Run on the filesystem thread with live mounts and a terminated `dirname`
/// that remains valid through the search.
#[no_mangle]
pub unsafe extern "C" fn FS_DirectoryExists(dirname: *const c_char) -> c_int {
    // SAFETY: dirname is a terminated input. Use its bytes only during
    // archive scans, never across a directory probe.
    let len = unsafe { strlen(dirname) };
    let mut path = [0 as c_char; MAX_OSPATH];
    let probe = |_, source: LookupSource| {
        let found = match source {
            Source::Pak(pak) => {
                // SAFETY: only the populated prefix of the PAK directory is
                // scanned. Name fields are initialized through their NUL.
                let (files, count) = unsafe { ((*pak).files, (*pak).numfiles as usize) };
                let names = (0..count).map(|i| {
                    // SAFETY: i is a populated slot. Do not borrow its tail.
                    unsafe { CStr::from_ptr((&raw const (*files.add(i)).name).cast()) }.to_bytes()
                });
                // SAFETY: len was measured on this still-live input.
                let dir = unsafe { core::slice::from_raw_parts(dirname.cast(), len) };
                lookup::contains_dir(dir, names)
            }
            Source::Zip(zip) => {
                // SAFETY: the loader retained count live ZIP directory slots.
                let (files, count) = unsafe { ((*zip).files, (*zip).numfiles as usize) };
                let names = (0..count).map(|i| {
                    // SAFETY: i is a populated slot. Read only through NUL.
                    unsafe { CStr::from_ptr((&raw const (*files.add(i)).name).cast()) }.to_bytes()
                });
                // SAFETY: len was measured on this still-live input.
                let dir = unsafe { core::slice::from_raw_parts(dirname.cast(), len) };
                lookup::contains_dir(dir, names)
            }
            Source::Directory(base) => {
                #[cfg(not(windows))]
                // SAFETY: this thread owns the cache; both names are live.
                if unsafe { case_cache::known_absent(base, dirname) } {
                    return None;
                }
                let is_dir = |name| {
                    // SAFETY: probe_loose supplies a terminated OS path.
                    (unsafe { Sys_FileType(name) } == FS_ENT_DIRECTORY).then_some(())
                };
                // SAFETY: path is private MAX_OSPATH storage, disjoint from
                // the mounted directory and caller's name.
                unsafe { probe_loose(base, dirname, path.as_mut_ptr(), true, is_dir) }.is_some()
            }
        };
        found.then_some(())
    };
    // SAFETY: the filesystem thread owns the list throughout these probes.
    unsafe { search_paths(FS_SEARCHPATHS, Scope::All, probe) }.is_some() as c_int
}

/// `FS_FileExistsInPak` -- is there a copy inside some pak, whether or not a
/// loose file is hiding it?  No syscalls, so ask it first.
///
/// # Safety
/// Run on the filesystem thread with live mounts, a terminated filename
/// and a null or independently writable path-id slot.
#[no_mangle]
pub unsafe extern "C" fn FS_FileExistsInPak(
    filename: *const c_char,
    path_id: *mut c_uint,
) -> c_int {
    // SAFETY: the name and id are caller-supplied; no stream is requested.
    let ret = unsafe { fs_open_file_in_pak(filename, core::ptr::null_mut(), path_id) };
    (ret >= 0) as c_int
}

/// The file a Quake music name stands for: `quake/music/<leaf>` with one
/// plain file name after the prefix, or None.  Pure, so
/// tools/test_quake_music.py runs it with rustc.
#[forbid(unsafe_code)]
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
/// private name `quake/music/<leaf>` (for a Quake map) and found
/// in the Quake mode's own gamedir (userdir first, then the install), then in
/// the folder of the mounted Quake PAK (its id1).  -1 when none has it.
///
/// # Safety
/// The filesystem thread must keep the current Quake mount and roots live.
/// `filename` is a C string; outputs are null or independently writable.
unsafe fn fs_quake_music_open(
    filename: *const c_char,
    file: *mut *mut LibcFile,
    path_id: *mut c_uint,
) -> c_long {
    // SAFETY: borrow the initialized name only to validate and copy its leaf.
    let name = unsafe { CStr::from_ptr(filename) }.to_bytes();
    let Some(leaf) = fs_quake_music_leaf(name) else {
        return -1;
    };
    let mut rel = [0u8; MAX_QPATH];
    if !lookup::music_path(leaf, &mut rel) {
        return -1;
    }

    let mut quakedir = [0 as c_char; MAX_OSPATH];
    // SAFETY: the mounted Quake path is terminated; the destination is a
    // separate MAX_OSPATH array.
    unsafe { q_strlcpy(quakedir.as_mut_ptr(), (&raw const FS_QUAKE_PAK).cast(), MAX_OSPATH) };
    lookup::parent(&mut quakedir);
    // SAFETY: the engine thread owns the current terminated gamedir name.
    let mode_dir = unsafe { FS_QuakeModeForGame((&raw const fs_gamedir_nopath).cast::<c_char>()) } != FS_QUAKE_NONE;
    let dirs: [*const c_char; 3] = [
        if mode_dir { (&raw const FS_USERDIR).cast::<c_char>() } else { core::ptr::null() },
        if mode_dir { (&raw const FS_GAMEDIR).cast::<c_char>() } else { core::ptr::null() },
        quakedir.as_ptr(),
    ];
    let mut ospath = [0 as c_char; MAX_OSPATH];
    let hit = dirs.into_iter().find_map(|dir| {
        // SAFETY: each non-null candidate is a live engine or local C string.
        if dir.is_null() || unsafe { *dir } == 0 {
            return None;
        }
        let stat = |path| {
            // SAFETY: probe_loose supplies a terminated OS path.
            let size = unsafe { Sys_filesize(path) };
            (size >= 0).then_some(size)
        };
        // SAFETY: both input names are terminated and the local OS path
        // provides MAX_OSPATH bytes, disjoint from both.
        unsafe { probe_loose(dir, rel.as_ptr().cast(), ospath.as_mut_ptr(), false, stat) }
    });
    let Some(size) = hit else {
        return -1;
    };
    // SAFETY: the successful probe initialized ospath. This thread owns
    // the last-lookup globals, and path_id is null or writable.
    unsafe {
        fs_filesize = size;
        q_strlcpy((&raw mut FS_LASTFILE_SOURCE).cast(), ospath.as_ptr(), MAX_OSPATH);
        if !path_id.is_null() {
            *path_id = 0;
        }
    }
    if !file.is_null() {
        // SAFETY: the path and mode are terminated, and the caller supplied
        // a writable stream slot.
        let stream = unsafe { fs_fopen(ospath.as_ptr(), c"rb".as_ptr()) };
        // SAFETY: file is a distinct writable FILE slot.
        unsafe { *file = stream };
        if stream.is_null() {
            return -1;
        }
    }
    size
}

/// `FS_FileInGamedir` -- a readable loose file in fs_gamedir or fs_userdir,
/// never a pak member.
///
/// # Safety
/// Call on the filesystem thread with initialized roots and a terminated
/// `filename` that remains live across two path-buffer rotations.
#[no_mangle]
pub unsafe extern "C" fn FS_FileInGamedir(filename: *const c_char) -> c_int {
    paths::in_gamedir(|base| {
        // SAFETY: the input survives the rotation and the returned path is
        // inspected immediately, before another slot can be reused.
        let path = unsafe { FS_MakePath(base, core::ptr::null_mut(), filename) };
        // SAFETY: FS_MakePath produced a terminated string in the live slot.
        unsafe { Sys_FileType(path) & FS_ENT_FILE != 0 }
    }) as c_int
}

/// `FS_UserdirHasFile` -- did the player put their own loose copy in the
/// userdir's `gamedir`?  False where there is no user directory, and false
/// where the userdir and the install directory are the same place.
///
/// # Safety
/// Use the initialized filesystem on its engine thread. `gamedir` and
/// `filename` must remain readable C strings throughout the lookup.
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

    // SAFETY: the inputs are live and each output is a distinct local
    // MAX_OSPATH array. These calls always terminate their output.
    unsafe {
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
    }
    // SAFETY: the path builders initialized both strings through NUL.
    if unsafe { strcmp(userpath.as_ptr(), basepath.as_ptr()) } == 0 {
        return 0;
    }

    let is_file = |path| {
        // SAFETY: probe_loose supplies a terminated OS path.
        (unsafe { Sys_FileType(path) } & FS_ENT_FILE != 0).then_some(())
    };
    // SAFETY: userpath and filename are terminated and the separate local
    // buffer has MAX_OSPATH bytes for the literal and case-resolved paths.
    unsafe { probe_loose(userpath.as_ptr(), filename, ospath.as_mut_ptr(), false, is_file) }
        .is_some() as c_int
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

mod path_rules {
    #![forbid(unsafe_code)]

    use super::{c_char, c_int, c_uint, is_dir_separator, MAX_QPATH};

    pub(super) fn next_path_id(previous: Option<c_uint>) -> c_uint {
        let path_id;
        if let Some(id) = previous {
            path_id = id << 1;
        } else {
            path_id = 1;
        }
        path_id
    }

    pub(super) fn single_component(dir: &[u8]) -> bool {
        !dir.is_empty() && dir != b"." && !dir.windows(2).any(|w| w == b"..")
            && !dir.iter().any(|&c| matches!(c, b'/' | b'\\' | b':'))
    }

    pub(super) fn wire_component(dir: &[u8]) -> bool {
        dir.len() < MAX_QPATH && single_component(dir)
            && !dir.eq_ignore_ascii_case(b"data1") && !dir.eq_ignore_ascii_case(b"portals")
            && dir.iter().all(|&c| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-' | b'.'))
    }

    pub(super) enum PathError {
        OutsideUserdir,
        MissingSeparator,
    }

    pub(super) fn start(path: &[u8], userdir: &[u8]) -> Result<usize, PathError> {
        let rest = path.strip_prefix(userdir).ok_or(PathError::OutsideUserdir)?;
        let Some(&first) = rest.first() else { return Ok(path.len()) };
        if is_dir_separator(first as c_char) {
            Ok(userdir.len() + 1)
        } else if userdir.last().is_some_and(|&c| !is_dir_separator(c as c_char)) {
            Err(PathError::MissingSeparator)
        } else {
            Ok(userdir.len())
        }
    }

    // Expose only the temporarily terminated prefix to the platform, and
    // restore the original path even when the directory creation fails.
    pub(super) fn create_dirs(
        path: &mut [u8], start: usize, mut mkdir: impl FnMut(&[u8]) -> c_int,
    ) -> c_int {
        for i in start..path.len() {
            let c = path[i];
            if is_dir_separator(c as c_char) {
                path[i] = 0;
                let err = mkdir(&path[..=i]);
                path[i] = c;
                if err != 0 {
                    return err;
                }
            }
        }
        0
    }
}

/// The `FSERR_MakePath_VABUF (…, "…%s…", …)` sites, without varargs: the tail
/// is formatted first and handed to the non-variadic builder the module owns.
/// The C's caller name and line number are passed through so an overflow reads
/// identically.
///
/// # Safety
/// The engine owns the active bases. caller is a C string and buf is
/// writable for siz bytes, disjoint from the base and caller.
unsafe fn fserr_make_path_vabuf_pak(
    caller: *const c_char,
    linenum: c_int,
    base: c_int,
    buf: *mut c_char,
    siz: usize,
    index: c_int,
) -> *mut c_char {
    let mut tail = [0 as c_char; MAX_OSPATH];

    // SAFETY: the local tail fits the formatted int; the caller supplies the output extent.
    unsafe {
        q_snprintf(tail.as_mut_ptr(), MAX_OSPATH, c"pak%i.pak".as_ptr(), index);
        fserr_make_path_buf(caller, linenum, base, buf, siz, tail.as_ptr())
    }
}

///
/// # Safety
/// As for fserr_make_path_vabuf_pak; name must also be a live C string.
unsafe fn fserr_make_path_vabuf_name(
    caller: *const c_char,
    linenum: c_int,
    base: c_int,
    buf: *mut c_char,
    siz: usize,
    name: *const c_char,
) -> *mut c_char {
    let mut tail = [0 as c_char; MAX_OSPATH];

    // SAFETY: snprintf bounds and terminates tail; the base and output satisfy the builder.
    unsafe {
        q_snprintf(tail.as_mut_ptr(), MAX_OSPATH, c"%s".as_ptr(), name);
        fserr_make_path_buf(caller, linenum, base, buf, siz, tail.as_ptr())
    }
}

/// The preview and mount must see the same archives, including the cap.
///
/// # Safety
/// scandir must stay a valid directory C string through enumeration.
unsafe fn fs_list_zips(
    scandir: *const c_char,
    names: &mut [[c_char; MAX_QPATH]; MAX_PK3_PER_DIR],
) -> usize {
    let mut find = FSFindC { priv_: core::ptr::null_mut(), name: [0; MAX_OSPATH] };
    let mut count = 0;
    // SAFETY: find is local, and both directory and pattern are terminated.
    let mut name = unsafe { Sys_FindFirstFile((&raw mut find).cast(), scandir, c"*.pk3".as_ptr()) };
    while !name.is_null() {
        if count == MAX_PK3_PER_DIR {
            // SAFETY: the count and live directory match the diagnostic's format.
            unsafe {
                CON_Printf(
                    PRINT_TERMONLY,
                    c"WARNING: more than %i pk3 files in %s, ignoring the rest\n".as_ptr(),
                    MAX_PK3_PER_DIR as c_int,
                    scandir,
                );
            }
            break;
        }
        // SAFETY: the current name lives until FindNext, and the row has MAX_QPATH bytes.
        unsafe {
            q_strlcpy(names[count].as_mut_ptr(), name, MAX_QPATH);
            name = Sys_FindNextFile((&raw mut find).cast());
        }
        count += 1;
    }
    // SAFETY: close exactly the context passed to FindFirst, including on early exit.
    unsafe { Sys_FindClose((&raw mut find).cast()) };
    count
}

/// # Safety
/// The caller exclusively owns the zone and the search list. A supplied
/// archive is live and transfers to the new node; a directory is a C string.
unsafe fn mount_path(path_id: c_uint, source: Mount) {
    // SAFETY: the zone returns aligned, zeroed storage or reports a fatal error.
    let search = unsafe {
        Z_Malloc(core::mem::size_of::<SearchPathC>() as c_int, Z_MAINZONE).cast::<SearchPathC>()
    };
    match source {
        // SAFETY: the node is private until linked; unused fields stay zero.
        Mount::Pak(pak) => unsafe { (*search).pack = pak },
        // SAFETY: the mounted zip is owned by the new node.
        Mount::Zip(zip) => unsafe { (*search).zip = zip },
        Mount::Dir(dir, line) => {
            // SAFETY: dir is terminated and the node has a fresh MAX_OSPATH field.
            unsafe {
                qerr_strlcpy(
                    c"FS_AddGameDirectory".as_ptr(), line,
                    (&raw mut (*search).filename).cast(), dir, MAX_OSPATH,
                );
            }
        }
    }
    // SAFETY: publish the initialized node on the engine's exclusive list.
    unsafe {
        (*search).path_id = path_id;
        (*search).next = FS_SEARCHPATHS;
        FS_SEARCHPATHS = search;
    }
}

enum Mount {
    Pak(*mut PackC),
    Zip(*mut ZipPackC),
    Dir(*const c_char, c_int),
}

/// `FS_AddGameDirectory` -- set fs_gamedir/fs_userdir/fs_gamedir_nopath, add
/// the directory, then load every pak and every pk3 in it.  The C reaches the
/// userdir half with a `goto add_pakfile`; the loop here is the same control
/// flow (gamedir first, then the userdir when it is a different place).
///
/// # Safety
/// Requires exclusive filesystem and zone access. dir must remain a valid
/// C string independent of the path globals throughout the mount.
unsafe fn fs_add_game_directory(dir: *const c_char, base_fs: c_int) {
    // The searchpaths change: an open lookup batch starts over (#1225).
    // SAFETY: the caller owns the search path and its lookup batch.
    unsafe { FS_LookupBatchInvalidate() };
    let mut pakfile = [0 as c_char; MAX_OSPATH];

    // SAFETY: all three destinations are disjoint engine arrays of the
    // stated capacities, and dir is independent of the paths being built.
    unsafe {
        qerr_strlcpy(
            c"FS_AddGameDirectory".as_ptr(), 947,
            (&raw mut fs_gamedir_nopath).cast::<c_char>(), dir, MAX_QPATH,
        );
        fserr_make_path_buf(
            c"FS_AddGameDirectory".as_ptr(), 949, MAKEPATH_BASEDIR,
            (&raw mut FS_GAMEDIR).cast::<c_char>(), MAX_OSPATH, dir,
        );
        fserr_make_path_buf(
            c"FS_AddGameDirectory".as_ptr(), 951, MAKEPATH_USERBASE,
            (&raw mut FS_USERDIR).cast::<c_char>(),
            MAX_OSPATH,
            dir,
        );
        fs_quake_flavor_userdir(dir);
    }

    // SAFETY: a non-null head belongs to the current live search list.
    let previous = unsafe { FS_SEARCHPATHS.as_ref().map(|head| head.path_id) };
    let path_id = path_rules::next_path_id(previous);
    // SAFETY: dir is still live and the path id belongs to this mount.
    if unsafe { CStr::from_ptr(dir) }.to_bytes().eq_ignore_ascii_case(b"portals") {
        // SAFETY: the caller owns filesystem globals.
        unsafe { FS_PORTALS_PATH_ID = path_id; }
    }

    for base in [MAKEPATH_GAMEDIR, MAKEPATH_USERDIR] {
        let user = base == MAKEPATH_USERDIR;
        let game_dir = FS_GetGamedir();
        let user_dir = FS_GetUserdir();
        let scandir = if user { user_dir } else { game_dir };
        if user {
            // SAFETY: both paths were terminated by the builders above.
            if !do_userdirs() || unsafe { strcmp(game_dir, user_dir) } == 0 {
                break;
            }
            // SAFETY: user_dir names the initialized user path.
            unsafe { Sys_mkdir(user_dir, 1) };
        }

        // Probe all ten slots: the mission pack has only pak3, hw only pak4.
        for i in 0..10 {
            // SAFETY: the builder writes a terminated path to the local array
            // before the loader consumes it under the active zone ownership.
            let pak = unsafe {
                fserr_make_path_vabuf_pak(
                    c"FS_AddGameDirectory".as_ptr(), 974, base, pakfile.as_mut_ptr(), MAX_OSPATH, i,
                );
                fs_load_pack_file(pakfile.as_ptr(), i, base_fs, FS_QUAKE_NONE, None)
            };
            if !pak.is_null() {
                // SAFETY: the loader transfers this live pak to the search list.
                unsafe { mount_path(path_id, Mount::Pak(pak)) };
            }
        }

        // Each mount goes to the head, so the last alphabetical pk3 wins
        // over the other pk3s and paks. Loose files will beat all of them.
        let mut zipnames = [[0 as c_char; MAX_QPATH]; MAX_PK3_PER_DIR];
        // SAFETY: scandir remains the active, terminated directory.
        let numzips = unsafe { fs_list_zips(scandir, &mut zipnames) };
        if numzips > 1 {
            // SAFETY: the initialized prefix consists of numzips terminated
            // MAX_QPATH rows, as required by the comparator.
            unsafe { qsort(zipnames.as_mut_ptr().cast(), numzips, MAX_QPATH, fs_compare_zip_names) };
        }
        for name in &zipnames[..numzips] {
            // SAFETY: name is a terminated enumeration result, and pakfile
            // is writable for the builder's full output bound.
            let zip = unsafe {
                fserr_make_path_vabuf_name(
                    c"FS_AddGameDirectory".as_ptr(), 1028, base,
                    pakfile.as_mut_ptr(), MAX_OSPATH, name.as_ptr(),
                );
                fs_load_zip_file(pakfile.as_ptr(), base_fs, None)
            };
            if !zip.is_null() {
                // SAFETY: the loader transfers this live zip to the search list.
                unsafe { mount_path(path_id, Mount::Zip(zip)) };
            }
        }
        // SAFETY: scandir is the live path for this half of the mount.
        unsafe { mount_path(path_id, Mount::Dir(scandir, if user { 1048 } else { 1049 })) };
    }
}

use crate::zone::Cache_Flush;

extern "C" {
    /// engine/hexen2/host.h -- `qboolean host_initialized`.
    static host_initialized: c_int;
}

/// `_PRINT_NORMAL` -- what the C's `Con_Printf (fmt, ...)` macro passes.
use crate::print_flags::PRINT_NORMAL;
#[cfg(feature = "sv_main_hw")]
///
/// # Safety
/// The server owns its info buffer and dir is a disjoint C string.
unsafe fn set_hw_serverinfo(dir: *const c_char) {
    // SAFETY: the caller has exclusive access to the active server.
    let (info, size) = unsafe { crate::sv_main_hw::serverinfo() };
    // SAFETY: info and its matching capacity come from the server; key and value are terminated.
    unsafe { crate::info_str::Info_SetValueForStarKey(info, c"*gamedir".as_ptr(), dir, size) };
}


/// pointing the gamedir variables at "hw".
/// serverinfo write inside it is the hwsv-only hook.
///
/// # Safety
/// Requires exclusive access to initialized path globals and HW server state.
unsafe fn set_hw_dir() {
    let hw = c"hw".as_ptr();
    // SAFETY: all three arrays are exclusive, have the indicated capacities
    // and cannot alias the literal name or either base.
    unsafe {
        qerr_strlcpy(c"set_hw_dir".as_ptr(), 1143, (&raw mut fs_gamedir_nopath).cast(), hw, MAX_QPATH);
        fserr_make_path_buf(
            c"set_hw_dir".as_ptr(), 1145, MAKEPATH_BASEDIR,
            (&raw mut FS_GAMEDIR).cast(), MAX_OSPATH, hw,
        );
        fserr_make_path_buf(
            c"set_hw_dir".as_ptr(), 1147, MAKEPATH_USERBASE,
            (&raw mut FS_USERDIR).cast(), MAX_OSPATH, hw,
        );
    }
    #[cfg(feature = "sv_main_hw")]
    // SAFETY: the server info buffer is live and hw points to a literal.
    unsafe { set_hw_serverinfo(hw) };
}

/// `FS_HWGamedir` (H2W_INTEGRATED only in the C).  A wire string must be one
/// safe directory component: not empty, not a path, not traversal, not a
/// reserved local base directory, and only [A-Za-z0-9_.-].
///
/// # Safety
/// Requires exclusive access to initialized search paths and cache. dir is
/// a C string that survives cache flushes, path replacement and callbacks.
#[no_mangle]
pub unsafe extern "C" fn FS_HWGamedir(dir: *const c_char) -> c_int {
    // The searchpaths change: an open lookup batch starts over (#1225).
    // SAFETY: the engine owns the active batch and dir is terminated.
    unsafe { FS_LookupBatchInvalidate() };
    // SAFETY: borrow the wire string only for validation.
    if !path_rules::wire_component(unsafe { CStr::from_ptr(dir) }.to_bytes()) {
        return 0;
    }

    // SAFETY: saved search paths are touched only during exclusive game switches.
    if unsafe { FS_HW_SAVED_PATHS.is_null() } {
        // Keep the local game's paths alive, but out of the server's search
        // order; only temporary HW/mod entries above the base are freed.
        // SAFETY: matching source and backup arrays are disjoint, initialized
        // and the original list stays allocated until restoration.
        unsafe {
            FS_HW_SAVED_PATHS = FS_SEARCHPATHS;
            q_strlcpy(
                (&raw mut FS_HW_SAVED_GAME).cast(), (&raw const fs_gamedir_nopath).cast(), MAX_QPATH,
            );
            q_strlcpy((&raw mut FS_HW_SAVED_GAMEDIR).cast(), FS_GetGamedir(), MAX_OSPATH);
            q_strlcpy((&raw mut FS_HW_SAVED_USERDIR).cast(), FS_GetUserdir(), MAX_OSPATH);
            FS_HW_SAVED_FLAGS = gameflags;
            FS_SEARCHPATHS = FS_BASE_SEARCHPATHS;
        }
    } else {
        // SAFETY: only temporary mounts precede the still-live base sentinel.
        unsafe { fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0) };
    }
    // SAFETY: the engine owns the cache and paths. No borrowed mount survives the flush.
    unsafe {
        Cache_Flush();
        fs_add_game_directory(c"hw".as_ptr(), 0);
    }
    // SAFETY: the caller keeps dir alive across the base mount.
    if unsafe { q_strcasecmp(dir, c"hw".as_ptr()) } != 0 {
        // SAFETY: this validated component is independent of the path globals.
        unsafe { fs_add_game_directory(dir, 0) };
    }
    1
}

/// `FS_HWRestore` -- put the local game's searchpath back, as it was before
/// the H2W server took the gamedir over.
///
/// # Safety
/// Requires exclusive search path and cache access. Saved local mounts
/// must not have been freed while the temporary HW mounts were active.
#[no_mangle]
pub unsafe extern "C" fn FS_HWRestore() {
    // The searchpaths change: an open lookup batch starts over (#1225).
    // SAFETY: the caller owns the lookup batch and the saved list.
    unsafe { FS_LookupBatchInvalidate() };
    // SAFETY: no concurrent game switch can change the saved head.
    if unsafe { FS_HW_SAVED_PATHS.is_null() } {
        return;
    }
    // SAFETY: the base sentinel belongs to the active list. Only temporary
    // nodes are released and no reference is kept across either callback.
    unsafe {
        Cache_Flush();
        fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);
    }
    // SAFETY: the still-owned saved list and its disjoint, size-matched
    // backup arrays were populated by FS_HWGamedir.
    unsafe {
        FS_SEARCHPATHS = FS_HW_SAVED_PATHS;
        FS_HW_SAVED_PATHS = core::ptr::null_mut();
        gameflags = FS_HW_SAVED_FLAGS;
        q_strlcpy(
            (&raw mut fs_gamedir_nopath).cast(), (&raw const FS_HW_SAVED_GAME).cast(), MAX_QPATH,
        );
        q_strlcpy((&raw mut FS_GAMEDIR).cast(), (&raw const FS_HW_SAVED_GAMEDIR).cast(), MAX_OSPATH);
        q_strlcpy((&raw mut FS_USERDIR).cast(), (&raw const FS_HW_SAVED_USERDIR).cast(), MAX_OSPATH);
    }
}

/// `FS_Gamedir` -- set the gamedir and path to a different directory.  Hexen II
/// uses it for `-game`; HexenWorld calls it on every map change from
/// CL_ParseServerData and from SV_Gamedir_f, which is why the three reserved
/// names below exist at all.
///
/// # Safety
/// Requires exclusive access to initialized search paths and cache. dir is
/// a C string that survives cache flushes, path replacement and callbacks.
#[no_mangle]
pub unsafe extern "C" fn FS_Gamedir(dir: *const c_char) {
    // The searchpaths change: an open lookup batch starts over (#1225).
    // SAFETY: filesystem mutation is serialized by the caller.
    unsafe { FS_LookupBatchInvalidate() };
    // SAFETY: the input is terminated; this borrow ends before any callbacks.
    if !path_rules::single_component(unsafe { CStr::from_ptr(dir) }.to_bytes()) {
        let message = c"gamedir should be a single directory name, not a path\n".as_ptr();
        // SAFETY: the engine controls the host flag and message takes no varargs.
        if unsafe { host_initialized } == 0 {
            // SAFETY: message is a static format without arguments.
            unsafe { Sys_Error(message) };
        }
        // SAFETY: same literal for the nonfatal diagnostic.
        unsafe { CON_Printf(PRINT_NORMAL, message) };
        return;
    }

    // SAFETY: both the current name and the request are terminated.
    if unsafe { q_strcasecmp((&raw const fs_gamedir_nopath).cast(), dir) } == 0 {
        return; // still the same
    }

    // free up any current game dir info: the top searchpath dir will be hw and
    // any gamedirs set by this very procedure are removed.
    // SAFETY: the live base sentinel bounds the list being removed.
    unsafe { fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0) };

    // flush all data, so it will be forced to reload
    // SAFETY: the caller owns the engine cache; no borrow crosses the flush.
    unsafe { Cache_Flush() };
    // The listings stay correct on their own (each use re-stats); this only
    // frees the old game's directories, which are no longer searched.
    #[cfg(not(windows))]
    // SAFETY: no concurrent case lookup may use these directory listings.
    unsafe { case_cache::flush() };

    // check for reserved gamedirs
    // SAFETY: the request outlives the flush; only borrow for this comparison.
    if unsafe { q_strcasecmp(dir, c"hw".as_ptr()) } == 0 {
        if crate::HWSV {
            // the hw server went back to pure hw: adjust our variables
            // SAFETY: this is an exclusive HW server switch.
            unsafe { set_hw_dir() };
        } else if crate::H2W_INTEGRATED {
            // The HexenWorld client lives inside a plain Hexenwail launch whose
            // base searchpaths were built for data1; the server-directed
            // gamedir has to be mounted now or every model, sound and map it
            // references -- hw/pak4.pak especially -- is unresolvable.
            // SAFETY: dir is a validated component, still live after the flush.
            unsafe { fs_add_game_directory(dir, 0) };
        } else {
            // hw is reserved for hexenworld only; hexen2 should not use it
            // SAFETY: the diagnostic is a literal without arguments.
            unsafe {
                CON_Printf(
                    PRINT_NORMAL,
                    c"WARNING: Gamedir not set to hw :\nIt is reserved for HexenWorld.\n".as_ptr(),
                );
            }
        }
        return;
    }

    // SAFETY: dir still names the caller's terminated, independent request.
    let reserved = unsafe {
        q_strcasecmp(dir, c"portals".as_ptr()) == 0 || q_strcasecmp(dir, c"data1".as_ptr()) == 0
    };
    if reserved {
        // hw must stay above portals and data1 in the hierarchy.
        if crate::HWSV {
            // SAFETY: this is an exclusive HW server switch.
            unsafe { set_hw_dir() };
        }
        return;
    }

    // SAFETY: the new component is valid and independent of path globals.
    unsafe { fs_add_game_directory(dir, 0) };
    #[cfg(feature = "sv_main_hw")]
    // SAFETY: the request remains valid through publication to the server.
    unsafe { set_hw_serverinfo(dir) };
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
    fn Host_Error(fmt: *const c_char, ...) -> !;
    fn SV_Error(fmt: *const c_char, ...) -> !;
    fn fwrite(ptr: *const c_void, size: usize, n: usize, f: *mut LibcFile) -> usize;
}

/// `COPY_READ_BUFSIZE` from quakefs.c:1297.
const COPY_READ_BUFSIZE: usize = 8192;

/// `FS_CopyFile` -- copy a file, creating the destination's directories.  
/// Reachable from the background save worker, so it must stay free of zone
/// allocation and console output: FS_CreatePath only needs a mutable copy,
/// which the stack provides, and the caller reports failures with both paths.
///
/// # Safety
/// Non-null arguments must be readable C strings through the copy. The
/// host user base must be initialized and stable, including on the worker.
#[no_mangle]
pub unsafe extern "C" fn FS_CopyFile(
    frompath: *const c_char,
    topath: *const c_char,
) -> c_int {
    let mut tmp = [0 as c_char; MAX_OSPATH];

    if frompath.is_null() || topath.is_null() {
        return 1;
    }
    // SAFETY: topath is terminated and tmp is a disjoint MAX_OSPATH array.
    if unsafe { q_strlcpy(tmp.as_mut_ptr(), topath, MAX_OSPATH) } >= MAX_OSPATH {
        return 1;
    }
    // create directories up to the dest file
    // SAFETY: tmp is a private mutable, terminated copy.
    let err = unsafe { FS_CreatePath(tmp.as_mut_ptr()) };
    if err != 0 {
        return err;
    }

    // SAFETY: both non-null paths remain live through the platform copy.
    unsafe { Sys_CopyFile(frompath, topath) }
}

/// `FS_WriteFileFromHandle` -- copy an already-open file's first `size` bytes
/// to a path, creating directories as needed.
///
/// # Safety
/// Non-null fromfile must be an open, readable stream under caller control;
/// non-null topath must remain a C string. Host paths and console must be live.
#[no_mangle]
pub unsafe extern "C" fn FS_WriteFileFromHandle(
    fromfile: *mut LibcFile,
    topath: *const c_char,
    size: usize,
) -> c_int {
    let mut buf = [0 as c_char; COPY_READ_BUFSIZE];
    let mut tmp = [0 as c_char; MAX_OSPATH];

    let caller = c"FS_WriteFileFromHandle".as_ptr();
    if fromfile.is_null() || topath.is_null() {
        // SAFETY: caller is a static C string matching %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s: null input\n".as_ptr(), caller) };
        return 1;
    }
    // SAFETY: topath is terminated and tmp is a private MAX_OSPATH array.
    if unsafe { q_strlcpy(tmp.as_mut_ptr(), topath, MAX_OSPATH) } >= MAX_OSPATH {
        // SAFETY: caller is a static C string matching %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s: path too long\n".as_ptr(), caller) };
        return 1;
    }

    // SAFETY: tmp is a private, writable copy with a terminator.
    let err = unsafe { FS_CreatePath(tmp.as_mut_ptr()) };
    if err != 0 {
        // SAFETY: caller is a static C string matching %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s: unable to create directory\n".as_ptr(), caller) };
        return err;
    }

    // SAFETY: the caller keeps topath valid through the open.
    let out = unsafe { fs_fopen(topath, c"wb".as_ptr()) };
    if out.is_null() {
        // The C names the path first and the function second here.
        // SAFETY: both arguments are live C strings matching the format.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s: unable to create %s\n".as_ptr(), topath, caller) };
        return 1;
    }

    let mut remaining = size;
    while remaining != 0 {
        let count = remaining.min(buf.len());
        // SAFETY: both streams are open. Write only a completely read
        // chunk; count cannot exceed the private scratch buffer.
        let copied = unsafe {
            fread(buf.as_mut_ptr().cast(), 1, count, fromfile) == count
                && fwrite(buf.as_ptr().cast(), 1, count, out) == count
        };
        if !copied {
            break;
        }
        remaining -= count;
    }
    // SAFETY: out was opened here and has not been closed, even on short I/O.
    unsafe { fclose(out) };
    (remaining != 0) as c_int
}

/// `FS_WriteFile` -- write a buffer under the user's gamedir.
///
/// # Safety
/// filename is a C string; data must remain readable for len bytes across
/// console callbacks. Requires initialized, exclusive filesystem access.
#[no_mangle]
pub unsafe extern "C" fn FS_WriteFile(
    filename: *const c_char,
    data: *const c_void,
    len: usize,
) -> c_int {
    let mut name = [0 as c_char; MAX_OSPATH];
    let mut err: c_int = 0;

    // SAFETY: the path builder receives a disjoint output and error slot
    // with a live filename and initialized user directory.
    unsafe {
        FS_MakePath_BUF(MAKEPATH_USERDIR, &mut err, name.as_mut_ptr(), MAX_OSPATH, filename);
    }
    if err != 0 {
        let reason = c"FS_WriteFile: 1359: string buffer overflow!".as_ptr();
        if crate::HWSV {
            // SAFETY: static diagnostic with no arguments on the server.
            unsafe { SV_Error(reason) };
        }
        // SAFETY: static diagnostic with no arguments on the host.
        unsafe { Host_Error(reason) };
    }

    // SAFETY: the successful builder terminated the local path.
    let f = unsafe { fs_fopen(name.as_ptr(), c"wb".as_ptr()) };
    if f.is_null() {
        // SAFETY: filename is a live C string matching %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"Error opening %s\n".as_ptr(), filename) };
        return 1;
    }

    // SAFETY: both names are live C strings for the duration of the diagnostic.
    unsafe {
        CON_Printf(PRINT_TERMONLY, c"%s: %s\n".as_ptr(), c"FS_WriteFile".as_ptr(), name.as_ptr());
    }
    // SAFETY: f is privately owned, data has the requested extent, and
    // the active lookup batch must see even a partial write after close.
    let size = unsafe { fwrite(data, 1, len, f) };
    // SAFETY: this is the only close and the caller owns the lookup batch.
    unsafe {
        fclose(f);
        FS_LookupBatchInvalidate();
    }
    if size != len {
        // SAFETY: filename remains a valid string across the write.
        unsafe { CON_Printf(PRINT_NORMAL, c"Error in writing %s\n".as_ptr(), filename) };
        return 1;
    }
    0
}

/// `FS_CreatePath` -- make every directory component under the user's path.
/// The path must either name a file or end in a separator when the full path
/// is meant to exist.
///
/// # Safety
/// A non-null path is an exclusively writable C string. Host parameters
/// and their userdir string must remain readable during this operation.
#[no_mangle]
pub unsafe extern "C" fn FS_CreatePath(path: *mut c_char) -> c_int {
    let caller = c"FS_CreatePath".as_ptr();
    // SAFETY: non-null path points to a terminated string, even if empty.
    if path.is_null() || unsafe { *path } == 0 {
        // SAFETY: caller is a static string matching %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s: no path!\n".as_ptr(), caller) };
        return 1;
    }
    // SAFETY: path remains readable until the mutable view below.
    let bytes = unsafe { CStr::from_ptr(path) }.to_bytes();
    if bytes.windows(2).any(|w| w == b"..") {
        // SAFETY: static format with no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Relative pathnames are not allowed.\n".as_ptr()) };
        return 1;
    }
    // SAFETY: the initialized host owns a stable terminated user base.
    let userdir = unsafe { CStr::from_ptr((*host_parms).userdir) };
    let start = match path_rules::start(bytes, userdir.to_bytes()) {
        Ok(start) => start,
        Err(path_rules::PathError::OutsideUserdir) => {
            // SAFETY: static format with no arguments.
            unsafe { Sys_Error(c"Attempted to create a directory out of user's path".as_ptr()) }
        }
        Err(path_rules::PathError::MissingSeparator) => {
            // SAFETY: caller is a static C string matching %s.
            unsafe { CON_Printf(PRINT_NORMAL, c"%s: bad path\n".as_ptr(), caller) };
            return 1;
        }
    };
    let len = bytes.len();
    // SAFETY: the measured, exclusively writable extent excludes the final
    // terminator; neither shared view is used during mutation.
    let path = unsafe { core::slice::from_raw_parts_mut(path.cast(), len) };
    path_rules::create_dirs(path, start, |prefix| {
        // SAFETY: each prefix ends with a temporary NUL. mkdir reads it synchronously.
        unsafe { Sys_mkdir(prefix.as_ptr().cast(), 0) }
    })
}

//============================================================================
// the load layer
//============================================================================
use crate::zone::{Cache_Alloc, Hunk_AllocName, Hunk_TempAlloc};

extern "C" {
    /// engine/h2shared/common.h:101 -- the basename used as a hunk tag.
    fn COM_FileBase(input: *const c_char, out: *mut c_char, outsize: usize);
}

mod load_rules {
    #![forbid(unsafe_code)]

    use super::{c_int, c_long, LOADFILE_STACK, LOADFILE_TEMPHUNK};

    // The trailing NUL must fit both the allocation and the C int passed
    // to the engine allocators, even on systems with a 64-bit long.
    pub(super) fn allocation_size(len: c_long) -> Option<c_int> {
        c_int::try_from(len).ok().filter(|&n| n >= 0)?.checked_add(1)
    }

    pub(super) fn destination(request: c_int, size: c_int, stack_size: c_long) -> c_int {
        if request == LOADFILE_STACK && c_long::from(size) > stack_size {
            LOADFILE_TEMPHUNK
        } else {
            request
        }
    }
}

/// `FS_AllocLoadBuffer` -- the allocation half of a load, split out so the
/// archive path can obtain a buffer by exactly the same rules before inflating
/// into it (uhexen2-pzha).
///
/// # Safety
/// The engine serializes loads. path is a C string and the selected
/// allocator is initialized, including the current zone, cache user or
/// writable caller buffer and capacity for those variants.
unsafe fn fs_alloc_load_buffer(path: *const c_char, usehunk: c_int, len: c_long) -> *mut u8 {
    let Some(size) = load_rules::allocation_size(len) else {
        // SAFETY: the path and C long match the diagnostic format.
        unsafe {
            Sys_Error(
                c"%s: %s is too large to load (%ld bytes)".as_ptr(),
                c"FS_AllocLoadBuffer".as_ptr(), path, len,
            );
        }
    };

    let mut base = [0 as c_char; 32];
    // SAFETY: path is terminated; the local tag buffer has the specified capacity.
    unsafe { COM_FileBase(path, base.as_mut_ptr(), base.len()) };
    // SAFETY: the load is serialized with updates to the stack capacity.
    let target = load_rules::destination(usehunk, size, unsafe { LOADSIZE });
    let buf = match target {
        // SAFETY: size is positive and the initialized hunk copies the local tag.
        LOADFILE_HUNK => unsafe { Hunk_AllocName(size, base.as_ptr()) },
        // SAFETY: size includes the terminator and the temp hunk is available.
        LOADFILE_TEMPHUNK => unsafe { Hunk_TempAlloc(size) },
        // SAFETY: the zone loader selected the active zone for this allocation.
        LOADFILE_ZONE => unsafe { Z_Malloc(size, ZONE_NUM) },
        // SAFETY: the cache loader supplied an exclusive live cache user.
        LOADFILE_CACHE => unsafe { Cache_Alloc(LOADCACHE, size, base.as_ptr()) },
        // SAFETY: destination checked the caller's extent including the terminator.
        LOADFILE_STACK => unsafe { LOADBUF.cast::<c_void>() },
        // SAFETY: size is positive and representable by size_t on all targets.
        LOADFILE_MALLOC => unsafe { malloc(size as usize) },
        // SAFETY: the diagnostic takes one literal C string.
        _ => unsafe { Sys_Error(c"%s: bad usehunk".as_ptr(), c"FS_AllocLoadBuffer".as_ptr()) },
    };
    if buf.is_null() {
        // SAFETY: both strings match the two %s arguments.
        unsafe {
            Sys_Error(
                c"%s: not enough space for %s".as_ptr(), c"FS_AllocLoadBuffer".as_ptr(), path,
            );
        }
    }
    let bytes = buf.cast::<u8>();
    // SAFETY: each successful allocation covers len bytes plus this terminator.
    unsafe { bytes.add(len as usize).write(0) };
    bytes
}

/// `FS_ReadIntoBuffer` -- allocate, read the whole thing, and define every
/// byte even when the read comes up short.
///
/// # Safety
/// Requires the selected load allocator and a stable path C string as in
/// fs_alloc_load_buffer. Ownership of the readable stream h transfers here.
unsafe fn fs_read_into_buffer(
    h: *mut LibcFile,
    path: *const c_char,
    usehunk: c_int,
    len: c_long,
) -> *mut u8 {
    // SAFETY: the current load owns its allocator state and path.
    let buf = unsafe { fs_alloc_load_buffer(path, usehunk, len) };
    // SAFETY: buf has at least len writable bytes. This function owns h
    // and closes it once, regardless of a short read.
    let nread = unsafe { fread(buf.cast(), 1, len as usize, h) };
    // SAFETY: h is still open and is not used again.
    unsafe { fclose(h) };

    // A short read means the promised length and the bytes that arrived
    // disagree.  Every caller sizes its parsing from fs_filesize rather than
    // from what was read, so the gap has to be filled: Hunk_AllocName hands
    // back zeroed memory but malloc, Cache_Alloc and the STACK buffer do not,
    // and on those paths the tail would be whatever the allocator held.
    // Deliberately not an error -- the loaders' contract is unchanged.
    // uhexen2-huys.
    if nread < len as usize {
        // SAFETY: nread bounds the initialized prefix; fill exactly the
        // remaining allocation before notifying callers of the short read.
        unsafe { buf.add(nread).write_bytes(0, len as usize - nread) };
        // SAFETY: path is live and the counts are passed as C unsigned long and long.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"WARNING: %s: short read on %s (%lu of %ld bytes)\n".as_ptr(),
                c"FS_ReadIntoBuffer".as_ptr(), path, nread as core::ffi::c_ulong, len,
            );
        }
    }

    buf
}

/// `FS_ReadZipIntoBuffer` -- inflate the DEFLATED entry the preceding
/// FS_OpenFile left in fs_lastzip.  Allocates by the same rules, so from the
/// caller's side only the bytes' origin differs.
///
/// # Safety
/// Requires the selected load allocator and a stable path C string as in
/// fs_alloc_load_buffer. The last lookup selected a mounted, len-byte deflated
/// entry and that mount must remain alive through extraction.
unsafe fn fs_read_zip_into_buffer(
    path: *const c_char,
    usehunk: c_int,
    len: c_long,
) -> *mut u8 {
    // SAFETY: capture the exact entry that supplied len, not the result of
    // a nested lookup during allocation. The caller keeps this mount alive.
    let (zip, entry) = unsafe { (FS_LASTZIP, FS_LASTZIPENTRY) };
    // SAFETY: the selected load destination and path are valid for this load.
    let buf = unsafe { fs_alloc_load_buffer(path, usehunk, len) };
    // SAFETY: buf covers the selected entry's uncompressed length.
    if unsafe { fs_zip_read_entry(zip, entry, buf.cast()) } == 0 {
        // SAFETY: define the entire payload on failure, just as for a short read.
        unsafe { buf.write_bytes(0, len as usize) };
        // SAFETY: the mounted archive and path provide live strings matching %s.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"WARNING: %s: corrupt deflate stream for %s in %s\n".as_ptr(),
                c"FS_ReadZipIntoBuffer".as_ptr(), path, (&raw const (*zip).filename).cast::<c_char>(),
            );
        }
    }

    buf
}

/// `FS_LoadFile`
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load. The
/// selected allocator state must satisfy fs_alloc_load_buffer.
unsafe fn fs_load_file(
    path: *const c_char,
    usehunk: c_int,
    path_id: *mut c_uint,
) -> *mut u8 {
    let mut h: *mut LibcFile = core::ptr::null_mut();

    // SAFETY: the current list and path are live; the output slots are disjoint.
    let len = unsafe { fs_open_file_internal(FS_SEARCHPATHS, path, &mut h, path_id, 0, 0) };
    if len < 0 {
        return core::ptr::null_mut();
    }
    if h.is_null() {
        // SAFETY: a successful lookup without a stream selected a len-byte deflated member.
        return unsafe { fs_read_zip_into_buffer(path, usehunk, len) };
    }
    // SAFETY: the lookup transferred the open stream to this load.
    unsafe { fs_read_into_buffer(h, path, usehunk, len) }
}

/// `FS_LoadHunkFileFromOSPath` -- load a loose file by its OS path, with the
/// same state left behind that the searchpath path leaves.
///
/// # Safety
/// Requires serialized filesystem and hunk access. ospath must remain a
/// live C string independent of the last-source output buffer.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadHunkFileFromOSPath(ospath: *const c_char) -> *mut u8 {
    // SAFETY: ospath is the caller's live, terminated path.
    let len = unsafe { Sys_filesize(ospath) };
    if len < 0 {
        return core::ptr::null_mut();
    }
    // SAFETY: path and mode are terminated strings.
    let h = unsafe { fs_fopen(ospath, c"rb".as_ptr()) };
    if h.is_null() {
        return core::ptr::null_mut();
    }

    // Callers read fs_filesize, file_from_pak and FS_LastFileSource() as state
    // left behind by the load: PR_LoadProgs uses fs_filesize three times, so a
    // stale one there corrupts the CRC and the bounds check silently.
    // SAFETY: this load owns provenance and the disjoint MAX_OSPATH output.
    unsafe {
        fs_filesize = len;
        file_from_pak = 0;
        q_strlcpy((&raw mut FS_LASTFILE_SOURCE).cast(), ospath, MAX_OSPATH);
    }
    // SAFETY: h is an owned readable stream and the hunk is initialized.
    unsafe { fs_read_into_buffer(h, ospath, LOADFILE_HUNK, len) }
}

/// `FS_LoadHunkFile`
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadHunkFile(path: *const c_char, path_id: *mut c_uint) -> *mut u8 {
    // SAFETY: the caller supplies the lookup arguments; the hunk needs no extra state.
    unsafe { fs_load_file(path, LOADFILE_HUNK, path_id) }
}

/// `FS_LoadHunkFileFromPak` -- pak members only, with the provenance state
/// left naming the pak rather than the loose file it stepped over.
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadHunkFileFromPak(
    path: *const c_char,
    path_id: *mut c_uint,
) -> *mut u8 {
    let mut h: *mut LibcFile = core::ptr::null_mut();

    // SAFETY: path names a live C string; h and optional path_id are disjoint outputs.
    let len = unsafe { fs_open_file_in_pak(path, &mut h, path_id) };
    if len < 0 {
        return core::ptr::null_mut();
    }

    if h.is_null() {
        // deflated archive entry -- inflate rather than read
        // SAFETY: a successful streamless lookup denotes the current len-byte member.
        return unsafe { fs_read_zip_into_buffer(path, LOADFILE_HUNK, len) };
    }

    // SAFETY: transfer the newly opened stream to the hunk reader.
    unsafe { fs_read_into_buffer(h, path, LOADFILE_HUNK, len) }
}

/// `FS_LoadZoneFile`
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load.
/// zone_id must select a live allocation zone.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadZoneFile(
    path: *const c_char,
    zone_id: c_int,
    path_id: *mut c_uint,
) -> *mut u8 {
    // SAFETY: the engine serializes selection of a live zone with the load.
    unsafe { ZONE_NUM = zone_id };
    // SAFETY: the caller supplies the lookup arguments and the zone is selected.
    unsafe { fs_load_file(path, LOADFILE_ZONE, path_id) }
}

/// `FS_LoadTempFile`
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadTempFile(path: *const c_char, path_id: *mut c_uint) -> *mut u8 {
    // SAFETY: the caller supplies the lookup arguments; the temporary hunk needs no extra state.
    unsafe { fs_load_file(path, LOADFILE_TEMPHUNK, path_id) }
}

/// `FS_LoadCacheFile` -- the client-only cache variant.  The C compiles it
/// out of the dedicated builds entirely; here it exists but is unreachable
/// there, and its only target-only symbol (Cache_Alloc) is the zone port's.
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load.
/// cu must be a writable, empty cache user that survives its cache entry.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadCacheFile(
    path: *const c_char,
    cu: *mut CacheUserC,
    path_id: *mut c_uint,
) {
    // SAFETY: cu belongs to this serialized load and outlives its cache entry.
    unsafe { LOADCACHE = cu };
    // SAFETY: the caller supplies the lookup arguments and valid cache user.
    unsafe { fs_load_file(path, LOADFILE_CACHE, path_id) };
}

/// `FS_LoadStackFile` -- uses the temp hunk when the file is larger than the
/// caller's buffer.
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load.
/// For positive bufsize, buffer must be disjoint and writable for bufsize
/// bytes. The result may borrow buffer or the temp hunk.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadStackFile(
    path: *const c_char,
    buffer: *mut c_void,
    bufsize: c_long,
    path_id: *mut c_uint,
) -> *mut u8 {
    // SAFETY: publish the caller's buffer and matching extent for this serialized load.
    unsafe {
        LOADBUF = buffer.cast::<u8>();
        LOADSIZE = bufsize;
    }
    // SAFETY: the destination selector falls back to the temp hunk if needed.
    unsafe { fs_load_file(path, LOADFILE_STACK, path_id) }
}

/// `FS_LoadMallocFile` -- returns malloc'd memory.
///
/// # Safety
/// Requires serialized filesystem and allocator access. path must stay a
/// valid C string across callbacks; path_id is null or a disjoint writable
/// unsigned int. Mounted archives must stay live throughout the load.
#[no_mangle]
pub unsafe extern "C" fn FS_LoadMallocFile(
    path: *const c_char,
    path_id: *mut c_uint,
) -> *mut u8 {
    // SAFETY: the caller supplies the lookup arguments; the C heap needs no extra state.
    unsafe { fs_load_file(path, LOADFILE_MALLOC, path_id) }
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
}

/// `MAX_GAMEDIRS` from quakefs.c:2240 -- how many subdirectories "game" probes.
const MAX_GAMEDIRS: usize = 128;

mod listing {
    #![forbid(unsafe_code)]

    use super::{c_int, SearchPathC, MAX_MATCHES, MAX_QPATH};

    // Follow links only after the visitor, and not at all on early exit.
    pub(super) fn walk(
        mut node: *mut SearchPathC,
        mut next: impl FnMut(*mut SearchPathC) -> *mut SearchPathC,
        mut visit: impl FnMut(*mut SearchPathC) -> bool,
    ) {
        while !node.is_null() && visit(node) {
            node = next(node);
        }
    }

    // A loose name is already relative. Archive directories are matched
    // case-sensitively, unlike the completion prefix and extension.
    pub(super) fn stem<'a>(
        name: &'a [u8], archive_dir: Option<&[u8]>, prefix: &[u8], ext: &[u8],
    ) -> Option<&'a [u8]> {
        let name = match archive_dir {
            None => name,
            Some([]) if name.contains(&b'/') => return None,
            Some(dir) => name.strip_prefix(dir)?,
        };
        // maplist matches the prefix before stripping the extension.
        if name.len() >= MAX_QPATH || name.len() <= ext.len()
            || !name.get(..prefix.len())?.eq_ignore_ascii_case(prefix)
        {
            return None;
        }
        let (base, suffix) = name.split_at(name.len() - ext.len());
        suffix.eq_ignore_ascii_case(ext).then_some(base)
    }

    pub(super) fn matches(pos: c_int, count: c_int) -> usize {
        (MAX_MATCHES - pos).clamp(0, count) as usize
    }
}

/// # Safety
/// Search paths must be initialized and stay mounted during the walk.
/// The visitor may not retain a borrow or release a node in the list.
unsafe fn walk_search_paths(visit: impl FnMut(*mut SearchPathC) -> bool) {
    // SAFETY: the engine serializes listing with mount changes.
    let head = unsafe { FS_SEARCHPATHS };
    listing::walk(
        head,
        // SAFETY: walk passes only non-null nodes reached through the live list.
        |node| unsafe { (*node).next },
        visit,
    );
}

/// `FS_ListSearchSubdirs` -- enumerate subdirectories of `relpath` across the
/// loose (non-archive) searchpath entries, highest priority first, skipping
/// case-insensitive duplicates.
///
/// # Safety
/// The search list must stay mounted. A non-null relpath is a C string;
/// non-null dirs must have maxdirs writable rows disjoint from the input.
#[no_mangle]
pub unsafe extern "C" fn FS_ListSearchSubdirs(
    relpath: *const c_char,
    dirs: *mut [c_char; 64],
    maxdirs: c_int,
) -> c_int {
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut buf = [[0 as c_char; 64]; 64];
    if relpath.is_null() || dirs.is_null() || maxdirs <= 0 {
        return 0;
    }
    let mut count = 0usize;
    let mut visit = |search: *mut SearchPathC| {
        // A zip, like a pak, has no directory name: listing it would instead
        // search the filesystem root. Only loose paths contribute rows.
        // SAFETY: walk_search_paths visits live, non-null nodes.
        let (pak, zip) = unsafe { ((*search).pack, (*search).zip) };
        if !pak.is_null() || !zip.is_null() {
            return true;
        }
        // SAFETY: both components are terminated, path has the specified
        // capacity, and the platform writes at most buf.len() complete rows.
        let n = unsafe {
            q_snprintf(
                path.as_mut_ptr(), MAX_OSPATH, c"%s/%s".as_ptr(),
                (&raw const (*search).filename).cast::<c_char>(), relpath,
            );
            Sys_ListDirectories(path.as_ptr(), buf.as_mut_ptr(), buf.len() as c_int)
        };
        for name in buf.iter().take(n.max(0) as usize) {
            // SAFETY: only the first count rows have been filled, each with
            // a terminated name. Unwritten output bytes need not be initialized.
            let duplicate = (0..count).any(|j| unsafe {
                q_strcasecmp(dirs.add(j).cast(), name.as_ptr()) == 0
            });
            if !duplicate {
                // SAFETY: count is below maxdirs and the stack row is disjoint.
                unsafe { q_strlcpy(dirs.add(count).cast(), name.as_ptr(), 64) };
                count += 1;
                if count == maxdirs as usize {
                    return false;
                }
            }
        }
        true
    };
    // SAFETY: this visitor reads mounted paths and writes only the caller's rows.
    unsafe { walk_search_paths(&mut visit) };
    count as c_int
}

/// `FS_Path_f` -- print the search path.
///
/// # Safety
/// Called on the command thread with the search paths kept mounted while
/// the console prints their names.
#[allow(dead_code)] // registered by FS_Init, which is the next group
unsafe extern "C" fn fs_path_f() {
    // SAFETY: the console is live and this format has no arguments.
    unsafe { CON_Printf(PRINT_NORMAL, c"Current search path:\n".as_ptr()) };
    let visit = |s: *mut SearchPathC| {
        // SAFETY: the base sentinel belongs to the current serialized search list.
        if s == unsafe { FS_BASE_SEARCHPATHS } {
            // SAFETY: static diagnostic without arguments.
            unsafe { CON_Printf(PRINT_NORMAL, c"----------\n".as_ptr()) };
        }
        // SAFETY: s is a non-null mounted node. Take only raw pointers,
        // never references to engine storage spanning a console callback.
        let (pack, zip) = unsafe { ((*s).pack, (*s).zip) };
        if !pack.is_null() {
            // SAFETY: the live pak provides the terminated filename and int count.
            unsafe {
                CON_Printf(
                    PRINT_NORMAL, c"%s (%i files)\n".as_ptr(),
                    (&raw const (*pack).filename).cast::<c_char>(), (*pack).numfiles,
                );
            }
        } else if !zip.is_null() {
            // SAFETY: the live zip provides the terminated filename and int count.
            unsafe {
                CON_Printf(
                    PRINT_NORMAL, c"%s (%i files)\n".as_ptr(),
                    (&raw const (*zip).filename).cast::<c_char>(), (*zip).numfiles,
                );
            }
        } else {
            // SAFETY: a loose node stores a terminated path in filename.
            unsafe { CON_Printf(PRINT_NORMAL, c"%s\n".as_ptr(), (&raw const (*s).filename).cast::<c_char>()) };
        }
        true
    };
    // SAFETY: a command listing only prints the live paths and cannot retain them.
    unsafe { walk_search_paths(visit) };
}

/// `FS_FreeNameList` -- release the names the last scan handed out.
///
/// # Safety
/// The caller owns the shared name list and zone. Previously returned
/// completion pointers must no longer be in use.
#[no_mangle]
pub unsafe extern "C" fn FS_FreeNameList() {
    // SAFETY: the list is exclusive; each counted slot owns one zone string.
    while unsafe { LISTNAME_COUNT } != 0 {
        // SAFETY: remove the last initialized pointer before handing it to the zone.
        let name = unsafe {
            LISTNAME_COUNT -= 1;
            LISTNAMES[LISTNAME_COUNT as usize]
        };
        // SAFETY: this slot was populated by Z_Strdup and is no longer counted.
        unsafe { Z_Free(name.cast()) };
    }
}

/// `addListName` -- add one already-trimmed name, skipping case-insensitive
/// duplicates.  Returns 0 when skipped, the new count when added, or -1 when
/// the list is full.
///
/// # Safety
/// name is a live C string. Requires exclusive access to the zone and list.
unsafe fn add_list_name(name: *const c_char) -> c_int {
    // SAFETY: the engine serializes scans and name releases.
    let count = unsafe { LISTNAME_COUNT };
    if count >= MAX_LISTNAMES as c_int {
        // SAFETY: static format without arguments.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"WARNING: reached maximum number of names to list\n".as_ptr());
        }
        return -1;
    }
    // SAFETY: every counted slot holds a live zone string. The comparison
    // is synchronous and does not change the list.
    if (0..count as usize).any(|i| unsafe { q_strcasecmp(LISTNAMES[i], name) == 0 }) {
        return 0;
    }
    // SAFETY: copy the terminated string before returning to the enumerator.
    let owned = unsafe { Z_Strdup(name) };
    // SAFETY: the scan owns the next slot and the capacity check passed.
    unsafe {
        LISTNAMES[count as usize] = owned;
        LISTNAME_COUNT = count + 1;
    }
    count + 1
}

/// `addFileName` -- prefix-filter a filename, strip its extension and add it.
/// The prefix is matched with the extension still on, which is what the
/// maplist command has always done.
///
/// # Safety
/// Requires an exclusive scan. filename and ext are live C strings;
/// partial is readable for len_partial bytes when nonzero.
unsafe fn add_file_name(
    filename: *const c_char,
    archive_dir: Option<&[u8]>,
    partial: *const c_char,
    len_partial: usize,
    ext: *const c_char,
) -> c_int {
    let prefix = if len_partial == 0 {
        &[][..]
    } else {
        // SAFETY: the scan supplies the prefix and its matching byte length.
        unsafe { core::slice::from_raw_parts(partial.cast::<u8>(), len_partial) }
    };
    // SAFETY: enumeration and the scan own terminated strings. Their
    // borrows end before the zone allocation or a list-full diagnostic.
    let (name, suffix) = unsafe { (CStr::from_ptr(filename), CStr::from_ptr(ext)) };
    let Some(stem) = listing::stem(name.to_bytes(), archive_dir, prefix, suffix.to_bytes()) else {
        return 0;
    };
    let mut cur_name = [0u8; MAX_QPATH];
    cur_name[..stem.len()].copy_from_slice(stem);
    // SAFETY: stem is shorter than the array so a trailing NUL remains.
    unsafe { add_list_name(cur_name.as_ptr().cast()) }
}

// Unix fnmatch must not reject mixed-case loose maps before add_file_name
// sees them. Windows wildcards already ignore case.
const BSP_GLOB: &CStr = if cfg!(windows) { c"*.bsp" } else { c"*.[bB][sS][pP]" };

/// `FS_ScanFilesEx` -- walk every searchpath collecting files with the given
/// extension.  `subdir` names a directory below the gamedir, or is NULL to
/// scan the root, in which case pak entries in subdirectories are ignored.
///
/// # Safety
/// Requires serialized access to mounted paths, the name list and zone.
/// subdir may be null; otherwise it and ext are C strings. prefix is valid
/// for pre_len bytes when nonzero. Inputs must outlive any list reset.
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
        // SAFETY: this scan owns the shared list and its previous names.
        unsafe { FS_FreeNameList() };
    }
    if !subdir.is_null() {
        // SAFETY: the directory is terminated and the local array has MAX_QPATH bytes.
        unsafe { q_snprintf(pakdir.as_mut_ptr(), MAX_QPATH, c"%s/".as_ptr(), subdir) };
    }
    // SAFETY: pakdir is zero-initialized or terminated by q_snprintf.
    let archive_dir = unsafe { CStr::from_ptr(pakdir.as_ptr()) }.to_bytes();
    // SAFETY: ext is a live scan parameter and the comparison uses a literal.
    let glob = if unsafe { strcmp(ext, c".bsp".as_ptr()) } == 0 {
        BSP_GLOB.as_ptr()
    } else {
        // SAFETY: the pattern buffer is sized to the bound and ext is terminated.
        unsafe { q_snprintf(pattern.as_mut_ptr(), MAX_QPATH, c"*%s".as_ptr(), ext) };
        pattern.as_ptr()
    };

    let visit = |search: *mut SearchPathC| {
        // SAFETY: walk_search_paths supplies one live node at a time.
        let (pak, zip) = unsafe { ((*search).pack, (*search).zip) };
        if !pak.is_null() || !zip.is_null() {
            // A zip lists members just like a pak; never glob its empty
            // directory name at the filesystem root.
            let count = if !pak.is_null() {
                // SAFETY: the node owns this mounted pak and its member table.
                unsafe { (*pak).numfiles }
            } else {
                // SAFETY: the node owns this mounted zip and its member table.
                unsafe { (*zip).numfiles }
            };
            return (0..count).all(|i| {
                // SAFETY: the selected archive owns count entries of the
                // corresponding type, each with a terminated name field.
                let name = if !pak.is_null() {
                    unsafe { (&raw const (*(*pak).files.add(i as usize)).name).cast::<c_char>() }
                } else {
                    // SAFETY: i is bounded by this zip's count.
                    unsafe { (&raw const (*(*zip).files.add(i as usize)).name).cast::<c_char>() }
                };
                // SAFETY: the mounted name and scan parameters remain live through the copy.
                unsafe { add_file_name(name, Some(archive_dir), prefix, pre_len, ext) >= 0 }
            });
        }

        let mut find = FSFindC { priv_: core::ptr::null_mut(), name: [0; MAX_OSPATH] };
        // SAFETY: a loose node owns a terminated directory string.
        let root = unsafe { (&raw const (*search).filename).cast::<c_char>() };
        let dir = if subdir.is_null() {
            root
        } else {
            // SAFETY: use va's result immediately, before the next formatter call.
            unsafe { va(c"%s/%s".as_ptr(), root, subdir) as *const c_char }
        };
        // SAFETY: the context is private, both search strings are live and terminated.
        let mut name = unsafe { Sys_FindFirstFile((&raw mut find).cast(), dir, glob) };
        while !name.is_null() {
            // SAFETY: name lives until the next step or close of this context.
            if unsafe { add_file_name(name, None, prefix, pre_len, ext) } < 0 {
                break;
            }
            // SAFETY: FindFirst initialized this still-open context.
            name = unsafe { Sys_FindNextFile((&raw mut find).cast()) };
        }
        // SAFETY: close once on exhaustion and also on early list overflow.
        unsafe { Sys_FindClose((&raw mut find).cast()) };
        name.is_null()
    };
    // SAFETY: enumeration only reads mounted nodes and never retains them.
    unsafe { walk_search_paths(visit) };
}

/// `FS_ScanFiles` -- the common case: one extension, starting a fresh list.
///
/// # Safety
/// Requires serialized access to mounted paths, the name list and zone.
/// subdir may be null; otherwise it and ext are C strings. prefix is valid
/// for pre_len bytes when nonzero. Inputs must outlive any list reset.
unsafe fn fs_scan_files(
    subdir: *const c_char,
    ext: *const c_char,
    prefix: *const c_char,
    pre_len: usize,
) {
    // SAFETY: the scan contract includes ownership of the list being reset.
    unsafe { fs_scan_files_ex(subdir, ext, prefix, pre_len, 1) };
}

/// `fillMatches` -- hand the scanned names to a tab-completion caller in the
/// ListCommands() shape: fill `buf[pos+i]`, return the count added.
///
/// # Safety
/// Requires a stable name list. If buf is not null, pos is nonnegative
/// and buf has writable pointer slots from pos up to MAX_MATCHES.
unsafe fn fill_matches(buf: *mut *const c_char, pos: c_int) -> c_int {
    if buf.is_null() {
        return 0;
    }

    // SAFETY: the scan has finished and its list is stable.
    let count = listing::matches(pos, unsafe { LISTNAME_COUNT });
    if count != 0 {
        // SAFETY: both spans contain count pointer slots; the caller's output
        // does not overlap the live name list. The strings remain zone-owned.
        unsafe {
            core::ptr::copy_nonoverlapping(
                (&raw const LISTNAMES).cast::<*const c_char>(), buf.add(pos as usize), count,
            );
        }
    }
    count as c_int
}

/// The `strlen(prefix)` the listers hand to the scanner.
///
/// # Safety
/// A non-null prefix must be a readable C string.
#[inline]
unsafe fn prefix_len(prefix: *const c_char) -> usize {
    if prefix.is_null() {
        0
    } else {
        // SAFETY: the null case was handled above.
        unsafe { strlen(prefix) }
    }
}

/// `ListMaps`
///
/// # Safety
/// Requires an exclusive scan with mounted paths and a live zone. prefix
/// is null or a C string independent of the old list. Non-null buf must
/// have writable slots from nonnegative pos up to MAX_MATCHES. Returned
/// names expire on the next scan or FS_FreeNameList.
#[no_mangle]
pub unsafe extern "C" fn ListMaps(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: the optional prefix is terminated and independent of the previous list.
    let pre_len = unsafe { prefix_len(prefix) };
    // SAFETY: the scan uses constant search parameters and the measured prefix.
    unsafe { fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, pre_len) };
    // SAFETY: the scan is complete and the caller supplies the output slots.
    unsafe { fill_matches(buf, pos) }
}

/// `ListDemos`
///
/// # Safety
/// Requires an exclusive scan with mounted paths and a live zone. prefix
/// is null or a C string independent of the old list. Non-null buf must
/// have writable slots from nonnegative pos up to MAX_MATCHES. Returned
/// names expire on the next scan or FS_FreeNameList.
#[no_mangle]
pub unsafe extern "C" fn ListDemos(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: the optional prefix is terminated and independent of the previous list.
    let pre_len = unsafe { prefix_len(prefix) };
    // SAFETY: the scan uses constant search parameters and the measured prefix.
    unsafe { fs_scan_files(core::ptr::null(), c".dem".as_ptr(), prefix, pre_len) };
    // SAFETY: the scan is complete and the caller supplies the output slots.
    unsafe { fill_matches(buf, pos) }
}

/// `ListCfgs`
///
/// # Safety
/// Requires an exclusive scan with mounted paths and a live zone. prefix
/// is null or a C string independent of the old list. Non-null buf must
/// have writable slots from nonnegative pos up to MAX_MATCHES. Returned
/// names expire on the next scan or FS_FreeNameList.
#[no_mangle]
pub unsafe extern "C" fn ListCfgs(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: the optional prefix is terminated and independent of the previous list.
    let pre_len = unsafe { prefix_len(prefix) };
    // SAFETY: the scan uses constant search parameters and the measured prefix.
    unsafe { fs_scan_files(core::ptr::null(), c".cfg".as_ptr(), prefix, pre_len) };
    // SAFETY: the scan is complete and the caller supplies the output slots.
    unsafe { fill_matches(buf, pos) }
}

/// `ListSkies` -- the union of png, tga and pcx `_rt` faces with the suffix
/// trimmed; the right face is enough to offer a name.
///
/// # Safety
/// Requires an exclusive scan with mounted paths and a live zone. prefix
/// is null or a C string independent of the old list. Non-null buf must
/// have writable slots from nonnegative pos up to MAX_MATCHES. Returned
/// names expire on the next scan or FS_FreeNameList.
#[no_mangle]
pub unsafe extern "C" fn ListSkies(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    // SAFETY: the optional prefix is terminated and independent of the previous list.
    let pre_len = unsafe { prefix_len(prefix) };
    for (i, suffix) in [c"_rt.png", c"_rt.tga", c"_rt.pcx"].iter().enumerate() {
        // SAFETY: all suffixes and the directory are literals. The scan owns
        // the list, resetting it only for the first pass over the prefix.
        unsafe {
            fs_scan_files_ex(c"gfx/env".as_ptr(), suffix.as_ptr(), prefix, pre_len, (i == 0) as c_int);
        }
    }
    // SAFETY: the scan is complete and the caller supplies the output slots.
    unsafe { fill_matches(buf, pos) }
}

/// `ListSaves` -- directories directly under the userdir holding an info.dat,
/// which is the same test Host_Loadgame_f applies before it reads one.
///
/// # Safety
/// Requires an exclusive scan with mounted paths and a live zone. prefix
/// is null or a C string independent of the old list. Non-null buf must
/// have writable slots from nonnegative pos up to MAX_MATCHES. Returned
/// names expire on the next scan or FS_FreeNameList.
#[no_mangle]
pub unsafe extern "C" fn ListSaves(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    let mut alldirs = [[0 as c_char; MAX_QPATH]; MAX_GAMEDIRS];
    let mut path = [0 as c_char; MAX_OSPATH];
    // SAFETY: the optional prefix is terminated and independent of the previous list.
    let pre_len = unsafe { prefix_len(prefix) };
    // SAFETY: the caller relinquishes all names from the previous scan.
    unsafe { FS_FreeNameList() };
    // SAFETY: the current user path is terminated and the output holds
    // exactly MAX_GAMEDIRS rows of the platform's required width.
    let numdirs = unsafe {
        Sys_ListDirectories(FS_GetUserdir(), alldirs.as_mut_ptr(), MAX_GAMEDIRS as c_int)
    };
    for dir in alldirs.iter().take(numdirs.max(0) as usize) {
        // SAFETY: a nonempty prefix and this enumerated row are live C strings.
        if pre_len != 0 && unsafe { q_strncasecmp(prefix, dir.as_ptr(), pre_len) } != 0 {
            continue;
        }
        // SAFETY: use the two terminated components to build a bounded path
        // and pass its still-live local storage to the synchronous stat.
        let kind = unsafe {
            q_snprintf(
                path.as_mut_ptr(), MAX_OSPATH, c"%s/%s/info.dat".as_ptr(), FS_GetUserdir(), dir.as_ptr(),
            );
            Sys_FileType(path.as_ptr())
        };
        if kind != FS_ENT_FILE {
            continue;
        }
        // SAFETY: the scan owns the name list and dir lives through duplication.
        if unsafe { add_list_name(dir.as_ptr()) } < 0 {
            break;
        }
    }
    // SAFETY: the scan is complete and the caller supplies the output slots.
    unsafe { fill_matches(buf, pos) }
}

//============================================================================
// the getters
//============================================================================

/// `FS_GetBasedir`
///
/// # Safety
/// Read on the engine thread. The borrowed pointer is valid only while
/// the filesystem base remains installed.
#[no_mangle]
pub unsafe extern "C" fn FS_GetBasedir() -> *const c_char {
    // SAFETY: the caller serializes reads with base changes.
    unsafe { fs_basedir_ptr() }
}

/// `FS_GetUserbase`
///
/// # Safety
/// Host parameters must be initialized and remain live while the returned
/// user base is used.
#[no_mangle]
pub unsafe extern "C" fn FS_GetUserbase() -> *const c_char {
    // SAFETY: host_parms points to the caller's initialized host parameters.
    unsafe { (*host_parms).userdir }
}

/// `FS_GetGamedir`
#[no_mangle]
pub extern "C" fn FS_GetGamedir() -> *const c_char {
    (&raw const FS_GAMEDIR).cast::<c_char>()
}

/// `FS_GetUserdir`
#[no_mangle]
pub extern "C" fn FS_GetUserdir() -> *const c_char {
    (&raw const FS_USERDIR).cast::<c_char>()
}

/// `FS_GetPortalsPathID`
///
/// # Safety
/// Serialize with mounts and changes of the game directory.
#[no_mangle]
pub unsafe extern "C" fn FS_GetPortalsPathID() -> c_uint {
    // SAFETY: no concurrent mount can write this id.
    unsafe { FS_PORTALS_PATH_ID }
}

/// `FS_GetGamedirPathID` -- the path_id of the gamedir added last, which is
/// the one fs_gamedir names; 0 before any gamedir exists.
///
/// # Safety
/// Serialize with changes of the search list and keep its head live.
#[no_mangle]
pub unsafe extern "C" fn FS_GetGamedirPathID() -> c_uint {
    // SAFETY: the caller keeps any non-null list head mounted during this read.
    let head = unsafe { FS_SEARCHPATHS.as_ref() };
    head.map_or(0, |s| s.path_id)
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
fn set_errno(value: c_int) {
    // SAFETY: each target's libc returns this thread's writable errno slot.
    unsafe { *errno_location() = value };
}

extern "C" {
    fn clearerr(f: *mut LibcFile);
    fn ferror(f: *mut LibcFile) -> c_int;
    fn fgetc(f: *mut LibcFile) -> c_int;
    fn fgets(s: *mut c_char, size: c_int, f: *mut LibcFile) -> *mut c_char;
}

mod handle_io {
    #![forbid(unsafe_code)]

    use super::{c_int, c_long, SEEK_CUR, SEEK_END, SEEK_SET};

    pub(super) fn read_size(length: c_long, pos: c_long, size: usize, count: usize) -> usize {
        let available = length.saturating_sub(pos).max(0) as usize;
        count.saturating_mul(size).min(available)
    }

    pub(super) fn seek(length: c_long, pos: c_long, offset: c_long, whence: c_int) -> Option<c_long> {
        let origin = match whence {
            SEEK_SET => 0,
            SEEK_CUR => pos,
            SEEK_END => length,
            _ => return None,
        };
        let target = origin.checked_add(offset)?;
        (target >= 0).then_some(target.min(length))
    }

    pub(super) fn line_capacity(length: c_long, pos: c_long, size: c_int) -> c_int {
        let available = length.saturating_sub(pos).saturating_add(1);
        available.min(c_long::from(size)) as c_int
    }

    pub(super) fn line_bytes(src: &[u8]) -> usize {
        src.iter().position(|&c| c == b'\n').map_or(src.len(), |i| i + 1)
    }
}

/// `FS_fread`
///
/// # Safety
/// A non-null fh must be an exclusively held, open FS handle. Its stream
/// or inflated payload must stay live and its position within the member.
/// Non-null ptr must be disjoint and writable for the requested bytes
/// up to the remaining member length.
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

    // SAFETY: fh is initialized and exclusive. Snapshot only the scalar
    // position and backing pointers, never a borrow spanning stdio.
    let (pos, length, data, file) = unsafe { ((*fh).pos, (*fh).length, (*fh).data, (*fh).file) };
    let count = handle_io::read_size(length, pos, size, nmemb);
    let bytes_read = if !data.is_null() {
        // SAFETY: the read is bounded by the payload after pos and the
        // caller supplies disjoint output for this many bytes.
        unsafe { memcpy(ptr, data.add(pos as usize).cast(), count) };
        count
    } else {
        // SAFETY: the caller owns the readable stream and output extent.
        unsafe { fread(ptr, 1, count, file) }
    };
    // SAFETY: the read was capped at the end of this exclusively held member.
    unsafe { (*fh).pos += bytes_read as c_long };
    // Unlike libc, the engine counts a partially read last element as whole.
    bytes_read.div_ceil(size)
}

/// `FS_fseek`
///
/// # Safety
/// A non-null fh must be an exclusively held, open FS handle. Its stream
/// or inflated payload must stay live and its position within the member.
#[no_mangle]
pub unsafe extern "C" fn FS_fseek(fh: *mut FSHandleC, offset: c_long, whence: c_int) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }

    // SAFETY: the caller supplies a live, initialized handle after the null check.
    let (pos, length) = unsafe { ((*fh).pos, (*fh).length) };
    let Some(offset) = handle_io::seek(length, pos, offset, whence) else {
        set_errno(EINVAL);
        return -1;
    };
    // SAFETY: the handle's backing is fixed throughout this seek.
    if unsafe { (*fh).data.is_null() } {
        // SAFETY: the stream is open and the member's start and bounded
        // offset describe a representable absolute position in this file.
        let ret = unsafe { fseek((*fh).file, (*fh).start + offset, SEEK_SET) };
        if ret < 0 {
            return ret;
        }
    }
    // SAFETY: update the exclusive handle only after a successful seek.
    unsafe { (*fh).pos = offset };
    0
}

/// `FS_fclose`
///
/// # Safety
/// If non-null, fh must transfer sole ownership of an open handle and its
/// stream or malloc-allocated data. The handle may not be reused after close.
#[no_mangle]
pub unsafe extern "C" fn FS_fclose(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    // SAFETY: the caller transfers the initialized handle and its backing.
    let data = unsafe { (*fh).data };
    if !data.is_null() {
        // SAFETY: the inflated payload was allocated by malloc and is uniquely owned.
        unsafe {
            free(data.cast());
            (*fh).data = core::ptr::null_mut();
        }
        return 0;
    }
    // SAFETY: the stream branch owns one open FILE and closes it exactly once.
    unsafe { fclose((*fh).file) }
}

/// `FS_ftell`
///
/// # Safety
/// Non-null fh must point to a live, initialized handle and remain
/// readable without concurrent modification.
#[no_mangle]
pub unsafe extern "C" fn FS_ftell(fh: *mut FSHandleC) -> c_long {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    // SAFETY: the caller keeps the non-null handle readable.
    unsafe { (*fh).pos }
}

/// `FS_rewind`
///
/// # Safety
/// A non-null fh must be an exclusively held, open FS handle. Its stream
/// or inflated payload must stay live and its position within the member.
#[no_mangle]
pub unsafe extern "C" fn FS_rewind(fh: *mut FSHandleC) {
    if fh.is_null() {
        return;
    }
    // SAFETY: fh is initialized and the backing remains stable.
    if unsafe { (*fh).data.is_null() } {
        // SAFETY: a stream-backed handle owns a live FILE and a member start.
        unsafe {
            clearerr((*fh).file);
            fseek((*fh).file, (*fh).start, SEEK_SET);
        }
    }
    // SAFETY: this call holds exclusive access to the member position.
    unsafe { (*fh).pos = 0 };
}

/// `FS_feof`
///
/// # Safety
/// Non-null fh must point to a live, initialized handle and remain
/// readable without concurrent modification.
#[no_mangle]
pub unsafe extern "C" fn FS_feof(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    // SAFETY: both scalar fields belong to the same readable, open handle.
    let at_end = unsafe { (*fh).pos >= (*fh).length };
    if at_end { -1 } else { 0 }
}

/// `FS_ferror`
///
/// # Safety
/// A non-null fh must be an exclusively held, open FS handle. Its stream
/// or inflated payload must stay live and its position within the member.
#[no_mangle]
pub unsafe extern "C" fn FS_ferror(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    // SAFETY: fh is non-null and initialized.
    if unsafe { !(*fh).data.is_null() } {
        // a memory-backed handle has no stream to fault
        return 0;
    }
    // SAFETY: only a stream-backed handle reaches libc.
    unsafe { ferror((*fh).file) }
}

/// `FS_fgetc`
///
/// # Safety
/// A non-null fh must be an exclusively held, open FS handle. Its stream
/// or inflated payload must stay live and its position within the member.
#[no_mangle]
pub unsafe extern "C" fn FS_fgetc(fh: *mut FSHandleC) -> c_int {
    if fh.is_null() {
        set_errno(EBADF);
        return EOF;
    }
    // SAFETY: fh is initialized and its backing is stable.
    let (pos, length, data) = unsafe { ((*fh).pos, (*fh).length, (*fh).data) };
    if pos >= length {
        return EOF;
    }
    if !data.is_null() {
        // SAFETY: pos is strictly within the initialized payload.
        let c = unsafe { *data.add(pos as usize) };
        // SAFETY: this handle is exclusively held and there was one byte left.
        unsafe { (*fh).pos += 1 };
        return c as c_int;
    }
    // SAFETY: the handle owns this readable FILE. Like the C implementation,
    // advance before fgetc, even when the stream then reports an error.
    unsafe {
        (*fh).pos += 1;
        fgetc((*fh).file)
    }
}

/// `FS_fgets`
///
/// # Safety
/// A non-null fh must be an exclusively held, open FS handle. Its stream
/// or inflated payload must stay live and its position within the member.
/// s must be a disjoint writable output for size bytes when size is positive.
#[no_mangle]
pub unsafe extern "C" fn FS_fgets(
    s: *mut c_char,
    size: c_int,
    fh: *mut FSHandleC,
) -> *mut c_char {
    // SAFETY: the same open-handle contract applies to the EOF probe.
    if unsafe { FS_feof(fh) } != 0 {
        return core::ptr::null_mut();
    }
    // SAFETY: the probe excluded a null handle and an exhausted member.
    let (pos, length, data) = unsafe { ((*fh).pos, (*fh).length, (*fh).data) };
    let size = handle_io::line_capacity(length, pos, size);
    if !data.is_null() {
        if size < 2 {
            return core::ptr::null_mut();
        }
        // SAFETY: line_capacity leaves a byte for the output terminator,
        // so the remaining initialized payload covers this entire view.
        let src = unsafe { core::slice::from_raw_parts(data.add(pos as usize), size as usize - 1) };
        let count = handle_io::line_bytes(src);
        // SAFETY: copy at most size - 1 bytes into the disjoint output and
        // terminate even when the last byte read was a newline.
        unsafe {
            core::ptr::copy_nonoverlapping(src.as_ptr(), s.cast::<u8>(), count);
            s.add(count).write(0);
            (*fh).pos += count as c_long;
        }
        return s;
    }

    // SAFETY: the handle owns a readable stream and s has the requested
    // capacity. No reference into the handle survives either stdio call.
    let ret = unsafe { fgets(s, size, (*fh).file) };
    // SAFETY: the still-open FILE position is relative to the enclosing
    // archive; publish the member-relative position on the exclusive handle.
    unsafe { (*fh).pos = ftell((*fh).file) - (*fh).start };
    ret
}

/// `FS_filelength`
///
/// # Safety
/// Non-null fh must point to a live, initialized handle and remain
/// readable without concurrent modification.
#[no_mangle]
pub unsafe extern "C" fn FS_filelength(fh: *mut FSHandleC) -> c_long {
    if fh.is_null() {
        set_errno(EBADF);
        return -1;
    }
    // SAFETY: the non-null handle remains initialized and readable.
    unsafe { (*fh).length }
}

//============================================================================
// the mod commands
//============================================================================
#[cfg(feature = "cmd")]
use crate::cmd::{Cbuf_AddText, Cbuf_Clear, Cmd_AddCommand, Cmd_Argc, Cmd_Argv, Cmd_StartupScript};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cbuf_AddText(text: *const c_char);
    fn Cbuf_Clear();
    fn Cmd_AddCommand(cmd_name: *const c_char, function: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> c_int;
    fn Cmd_Argv(arg: c_int) -> *const c_char;
    fn Cmd_StartupScript() -> *const c_char;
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
    fn VID_Lock();
    fn Con_ShowList(num: c_int, list: *const *const c_char);
}

mod game_data {
    #![forbid(unsafe_code)]

    use super::{
        big_short, c_char, c_int, c_uint, little_long, CStr, DHeaderC, BSP2VERSION, BSPVERSION,
        LUMP_ENTITIES, MAX_QPATH, POP,
    };

    // Draw, Sbar and SCR fetch these by name. Fail before reinitializing the
    // client: a missing lump would otherwise be a fatal W_GetLumpinfo error.
    pub(super) fn wad_unusable(wad: &[u8]) -> Option<&'static CStr> {
        if wad.len() < 12 || !wad.starts_with(b"WAD2") {
            return Some(c"its gfx.wad is not a WAD2 file");
        }
        let count = i32::from_le_bytes(wad[4..8].try_into().unwrap());
        let offset = i32::from_le_bytes(wad[8..12].try_into().unwrap());
        if count < 0 || offset < 0 || offset as usize > wad.len()
            || count as usize > (wad.len() - offset as usize) / 32
        {
            return Some(c"its gfx.wad is truncated");
        }
        let table = &wad[offset as usize..][..count as usize * 32];
        let names = table.chunks_exact(32).map(|entry| {
            let name = &entry[16..];
            &name[..name.iter().position(|&b| b == 0).unwrap_or(16)]
        });
        macro_rules! require {
            ($($name:literal),*) => {
                for (want, reason) in [$(($name, concat!("its gfx.wad has no ", $name, "\0"))),*] {
                    if !names.clone().any(|name| name.eq_ignore_ascii_case(want.as_bytes())) {
                        return Some(CStr::from_bytes_with_nul(reason.as_bytes()).unwrap());
                    }
                }
            };
        }
        require!("tinyfont", "num_0", "num_1", "num_2", "num_3", "num_4", "num_5",
            "num_6", "num_7", "num_8", "num_9", "num_minus", "num_colon", "num_slash",
            "ram", "net", "turtle");
        None
    }

    // A HexenWorld mod carries gamecode too. A bare maps/ directory or
    // one holding only .lit or .ent sidecars, though, is not a map pack.
    pub(super) fn is_gamedir(mut probe: impl FnMut(&CStr, Option<&CStr>) -> bool) -> bool {
        [c"/progs.dat", c"/hwprogs.dat", c"/pak0.pak", c"/pak1.pak", c"/pak2.pak",
         c"/pak3.pak", c"/pak4.pak", c"/pak5.pak", c"/pak6.pak", c"/pak7.pak",
         c"/pak8.pak", c"/pak9.pak"]
            .into_iter().any(|file| probe(file, None))
            || probe(c"", Some(c"*.pk3"))
            || probe(c"/maps", Some(super::BSP_GLOB))
    }

    pub(super) enum Archive<'a> {
        Pak(c_int),
        Zip(&'a [c_char; MAX_QPATH]),
    }

    pub(super) fn archives(
        zips: &[[c_char; MAX_QPATH]],
        check_overrides: bool,
    ) -> impl Iterator<Item = Archive<'_>> {
        // Only pak3 can identify the mission pack. Any archive can
        // override progs.dat, so the detailed probe needs all of them.
        let paks = if check_overrides { 0..10 } else { 3..4 };
        paks.map(Archive::Pak).chain(zips.iter().map(Archive::Zip))
    }

    pub(super) fn mod_candidate(dir: &CStr) -> bool {
        let name = dir.to_bytes();
        // Only the hwcl/hwsv binaries can use hw; portals was probed separately.
        !name.eq_ignore_ascii_case(b"hw") && !name.eq_ignore_ascii_case(b"portals")
    }

    pub(super) fn entities(header: &DHeaderC, capacity: usize) -> Option<(c_int, usize)> {
        if !matches!(little_long(header.version), BSPVERSION | BSP2VERSION) {
            return None;
        }
        let lump = header.lumps[LUMP_ENTITIES];
        let ofs = little_long(lump.fileofs);
        let len = little_long(lump.filelen);
        (ofs >= 0 && len > 0).then(|| (ofs, (len as usize).min(capacity)))
    }

    // Stop at '}' so the scan cannot leave worldspawn for the next entity.
    fn fs_map_title_quoted(input: &[u8]) -> Option<(&[u8], &[u8])> {
        let start = input.iter().position(|&b| b == b'"' || b == b'}')?;
        let quoted = input[start..].strip_prefix(b"\"")?;
        let end = quoted.iter().position(|&b| b == b'"')?;
        Some((&quoted[..end], &quoted[end + 1..]))
    }

    pub(super) fn fs_map_title(entities: &[u8]) -> Option<&[u8]> {
        let text = entities.split(|&b| b == 0).next()?;
        let start = text.iter().position(|&b| b == b'{')?;
        let mut rest = &text[start + 1..];
        loop {
            let (key, tail) = fs_map_title_quoted(rest)?;
            let (value, tail) = fs_map_title_quoted(tail)?;
            if key.eq_ignore_ascii_case(b"message") {
                // Preserve the original 256-byte title buffer's payload limit.
                return Some(&value[..value.len().min(255)]);
            }
            rest = tail;
        }
    }

    pub(super) fn random_map(random: c_uint, time: f64, count: c_int) -> c_int {
        (random.wrapping_add((time * 1000.0) as c_uint) % count as c_uint) as c_int
    }

    pub(super) fn skyboxes(mut scan: impl FnMut(&CStr, &CStr, bool)) {
        static SKYFACES: [&[u8; 2]; 6] = [b"rt", b"bk", b"lf", b"ft", b"up", b"dn"];
        static SKYEXTS: [&[u8; 4]; 3] = [b".png", b".tga", b".pcx"];
        static SKYDIRS: [&CStr; 2] = [c"gfx/env", c"skies"];
        let mut suffix = *b"_rt.png\0";
        let mut reset = true;
        for dir in SKYDIRS {
            for face in SKYFACES {
                suffix[1..3].copy_from_slice(face);
                for ext in SKYEXTS {
                    suffix[3..7].copy_from_slice(ext);
                    scan(dir, CStr::from_bytes_with_nul(&suffix).unwrap(), reset);
                    reset = false;
                }
            }
        }
    }

    pub(super) fn registered(check: &[u16; 128]) -> bool {
        check.iter().zip(&POP).all(|(&word, &want)| big_short(word) == want)
    }
}

/// # Safety
/// Run on the filesystem thread with a live search path and no intervening
/// file lookup that could replace the load's `fs_filesize`.
unsafe fn game_unusable() -> *const c_char {
    // SAFETY: The running host has initialized its dedicated flag and
    // search path. The malloc load takes a static name and no path ID.
    if unsafe { crate::zone::dedicated() } {
        return core::ptr::null();
    }
    let wad = unsafe { FS_LoadMallocFile(c"gfx.wad".as_ptr(), core::ptr::null_mut()) };
    if wad.is_null() {
        return c"it has no gfx.wad".as_ptr();
    }
    // SAFETY: The malloc loader initialized fs_filesize bytes, including
    // any short-read tail. The diagnostic is static, not a borrow of wad.
    let why = unsafe { game_data::wad_unusable(core::slice::from_raw_parts(wad, fs_filesize as usize)) };
    // SAFETY: This is the matching free of the successful malloc load.
    unsafe { free(wad.cast()); }
    why.map_or(core::ptr::null(), CStr::as_ptr)
}

/// # Safety
/// Read the dedicated flag on the initialized host thread.
unsafe fn quake_data_hint() -> *const c_char {
    // SAFETY: The caller supplies the live host state.
    if unsafe { crate::zone::dedicated() } {
        c"start the server with -quakemaps <that folder>/pak0.pak instead".as_ptr()
    } else {
        c"point quake_path at it and pick a mode from Mods > Quake".as_ptr()
    }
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
#[forbid(unsafe_code)]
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
///
/// # Safety
/// Both arguments must be readable C strings throughout the platform probes.
/// Run on the engine thread with the platform filesystem available.
#[no_mangle]
pub unsafe extern "C" fn FS_IsGamedir(basedir: *const c_char, dir: *const c_char) -> c_int {
    let mut path = [0 as c_char; MAX_OSPATH];
    game_data::is_gamedir(|suffix, glob| {
        // SAFETY: All three strings live through formatting into the full
        // disjoint local buffer. q_snprintf terminates even on truncation.
        unsafe {
            q_snprintf(path.as_mut_ptr(), path.len(), c"%s/%s%s".as_ptr(),
                basedir, dir, suffix.as_ptr());
        }
        let Some(glob) = glob else {
            // SAFETY: The formatted path is a live C string.
            return unsafe { Sys_FileType(path.as_ptr()) == FS_ENT_FILE };
        };
        // SAFETY: The maps directory probe uses the same local path.
        if !suffix.is_empty() && unsafe { Sys_FileType(path.as_ptr()) } != FS_ENT_DIRECTORY {
            return false;
        }
        let mut find = FSFindC { priv_: core::ptr::null_mut(), name: [0; MAX_OSPATH] };
        // SAFETY: The initialized search is private to this probe; no
        // pointer into it is used after the matching close, even on miss.
        unsafe {
            let name = Sys_FindFirstFile((&raw mut find).cast(), path.as_ptr(), glob.as_ptr());
            let found = !name.is_null();
            Sys_FindClose((&raw mut find).cast());
            found
        }
    }) as c_int
}

/// Examine one search path without opening or inflating the member.
///
/// # Safety
/// `search` must be null or head a live chain during this engine-thread lookup.
unsafe fn fs_campaign_progs(search: *mut SearchPathC, paks_only: c_int) -> bool {
    // SAFETY: A probe with neither output requested borrows the chain only
    // for the call; no archive handle or member escapes.
    let len = unsafe {
        fs_open_file_internal(
            search, c"progs.dat".as_ptr(), core::ptr::null_mut(), core::ptr::null_mut(), 1, paks_only,
        )
    };
    len >= 0
}

/// Start below any mods. Visit each portals root in mount order: its
/// archives beat the previous root's loose files; its loose directory
/// beats all its archives. Nothing is linked into the live game.
///
/// # Safety
/// The engine thread must own the initialized roots and non-mission base
/// chain. `loose` must be null or point to two exclusive writable ints.
#[no_mangle]
pub unsafe extern "C" fn FS_ProbeCampaigns(loose: *mut c_int) -> c_int {
    let mut flags = 0;
    let mut packed = false;
    let detailed = !loose.is_null();
    if detailed {
        // SAFETY: Probe the host's base chain and consume its source flag
        // immediately. Both output slots are writable by contract.
        unsafe {
            packed = fs_campaign_progs(FS_BASE_NOMP_SEARCHPATHS, 1);
            let found = packed && fs_campaign_progs(FS_BASE_NOMP_SEARCHPATHS, 0) && file_from_pak == 0;
            loose.write(found as c_int);
            loose.add(1).write(found as c_int);
        }
    }

    // SAFETY: Both roots are host-owned C strings stable throughout the probe.
    let roots = unsafe { [fs_basedir_ptr(), (*host_parms).userdir] };
    for (r, root) in roots.into_iter().enumerate() {
        // SAFETY: Compare the initialized host strings, not their addresses.
        if r != 0 && unsafe { strcmp(roots[0], root) } == 0 {
            break;
        }
        let mut entry = SearchPathC {
            path_id: 0,
            filename: [0; MAX_OSPATH],
            pack: core::ptr::null_mut(),
            zip: core::ptr::null_mut(),
            next: core::ptr::null_mut(),
        };
        // SAFETY: The local filename has MAX_OSPATH slots and root is a
        // stable C string. No reference into entry survives a lookup.
        let len = unsafe {
            q_snprintf(entry.filename.as_mut_ptr(), MAX_OSPATH, c"%s/portals".as_ptr(), root)
        };
        // SAFETY: The formatted name is terminated and fits if tested.
        if len >= MAX_OSPATH as c_int || unsafe { Sys_FileType(entry.filename.as_ptr()) } != FS_ENT_DIRECTORY {
            continue;
        }
        let mut zips = [[0 as c_char; MAX_QPATH]; MAX_PK3_PER_DIR];
        // SAFETY: The local array holds the full capped list of terminated names.
        let count = unsafe { fs_list_zips(entry.filename.as_ptr(), &mut zips) };
        let mut path = [0 as c_char; MAX_OSPATH];
        for archive in game_data::archives(&zips[..count], detailed) {
            let dir = entry.filename.as_ptr();
            match archive {
                game_data::Archive::Pak(i) => {
                    // SAFETY: The directory is terminated, the format takes
                    // a C int, and the loader only borrows the preview flag.
                    unsafe {
                        if q_snprintf(path.as_mut_ptr(), path.len(), c"%s/pak%i.pak".as_ptr(), dir, i)
                            >= MAX_OSPATH as c_int
                        {
                            continue;
                        }
                        entry.pack = fs_load_pack_file(path.as_ptr(), i, 1, FS_QUAKE_NONE, Some(&mut flags));
                    }
                }
                game_data::Archive::Zip(name) => {
                    // SAFETY: Both names are terminated local buffers;
                    // the preview never links the returned archive.
                    unsafe {
                        if q_snprintf(path.as_mut_ptr(), path.len(), c"%s/%s".as_ptr(), dir, name.as_ptr())
                            >= MAX_OSPATH as c_int
                        {
                            continue;
                        }
                        entry.zip = fs_load_zip_file(path.as_ptr(), 1, Some(&mut flags));
                    }
                }
            }
            if entry.pack.is_null() && entry.zip.is_null() {
                continue;
            }
            // SAFETY: Exactly one archive is live on this isolated node.
            if detailed && unsafe { fs_campaign_progs(&raw mut entry, 1) } {
                packed = true;
                // SAFETY: detailed means the second output slot exists.
                unsafe { loose.add(1).write(0); }
            }
            // SAFETY: Transfer the sole owned pointer to the matching free
            // and leave the node ready for the next probe or loose lookup.
            unsafe {
                if !entry.pack.is_null() {
                    fs_free_pack(core::mem::replace(&mut entry.pack, core::ptr::null_mut()));
                } else {
                    fs_free_zip(core::mem::replace(&mut entry.zip, core::ptr::null_mut()));
                }
            }
            if !detailed && flags & GAME_PORTALS != 0 {
                return 1;
            }
        }
        // SAFETY: The isolated node now contains only this root's loose directory.
        if detailed && packed && unsafe { fs_campaign_progs(&raw mut entry, 0) } {
            // SAFETY: detailed guarantees the expansion output slot.
            unsafe { loose.add(1).write(1); }
        }
    }
    (flags & GAME_PORTALS != 0) as c_int
}

/// `ListGames` -- everything Host_Game_f accepts: data1 unconditionally,
/// portals when installed, and every other game data directory under both
/// roots.
///
/// # Safety
/// Run with exclusive use of the host's shared scan list. `prefix` is null
/// or a C string independent of that list. For non-null `buf`, `pos` is a
/// nonnegative offset into MAX_MATCHES writable pointer slots. Results
/// borrow the list until the next scan or FS_FreeNameList.
#[no_mangle]
pub unsafe extern "C" fn ListGames(
    prefix: *const c_char,
    buf: *mut *const c_char,
    pos: c_int,
) -> c_int {
    let mut alldirs = [[0 as c_char; MAX_QPATH]; MAX_GAMEDIRS];
    // SAFETY: The prefix survives the reset; no earlier list is in use.
    let pre_len = unsafe { prefix_len(prefix) };
    // SAFETY: This scan owns the name list.
    unsafe { FS_FreeNameList(); }
    let matches = |name: &CStr| {
        // SAFETY: A positive length implies a live, non-null prefix.
        pre_len == 0 || unsafe { q_strncasecmp(prefix, name.as_ptr(), pre_len) } == 0
    };
    if matches(c"data1") {
        // SAFETY: The list duplicates the static name.
        unsafe { add_list_name(c"data1".as_ptr()); }
    }
    // SAFETY: The initialized roots are available; no override slots requested.
    if matches(c"portals") && unsafe { FS_ProbeCampaigns(core::ptr::null_mut()) } != 0 {
        // SAFETY: As for data1, the name is a static literal.
        unsafe { add_list_name(c"portals".as_ptr()); }
    }

    // Host_Game_f uses fs_basedir, not host_parms->basedir: -basedir
    // moves only the former. List the distinct roots in mount order.
    // SAFETY: Each platform scan fills at most the supplied number of
    // fixed-size slots and returns the count of terminated names.
    let mut numdirs = unsafe {
        Sys_ListDirectories(fs_basedir_ptr(), alldirs.as_mut_ptr(), MAX_GAMEDIRS as c_int)
    } as usize;
    // SAFETY: Both host roots are live, terminated paths.
    if unsafe { strcmp(fs_basedir_ptr(), (*host_parms).userdir) } != 0 {
        let remaining = &mut alldirs[numdirs..];
        // SAFETY: The second root gets only the unused suffix, even when full.
        numdirs += unsafe {
            Sys_ListDirectories((*host_parms).userdir, remaining.as_mut_ptr(), remaining.len() as c_int)
        } as usize;
    }
    for slot in &alldirs[..numdirs] {
        // SAFETY: Only initialized directory slots are visited.
        let dir = unsafe { CStr::from_ptr(slot.as_ptr()) };
        if !game_data::mod_candidate(dir) || !matches(dir) {
            continue;
        }
        // SAFETY: The name is local, not a borrow into the list. Reacquire
        // the second host root after the first probe.
        let installed = unsafe {
            FS_IsGamedir(fs_basedir_ptr(), dir.as_ptr()) != 0
                || FS_IsGamedir((*host_parms).userdir, dir.as_ptr()) != 0
        };
        // SAFETY: add_list_name duplicates this local C string.
        if installed && unsafe { add_list_name(dir.as_ptr()) } < 0 {
            break;
        }
    }
    // SAFETY: Pass through the caller's completion buffer contract.
    unsafe { fill_matches(buf, pos) }
}

/// The `Cmd_Argc() > 1 ? Cmd_Argv(1) : NULL` preamble every lister command
/// shares.
///
/// # Safety
/// The active command and its arguments must remain live until the prefix
/// is consumed by the scanner.
#[inline]
unsafe fn cmd_prefix_arg() -> (*const c_char, usize) {
    // SAFETY: Command dispatch owns the active argument vector.
    if unsafe { Cmd_Argc() } > 1 {
        // SAFETY: Argument 1 exists and is a terminated command string.
        let prefix = unsafe { Cmd_Argv(1) };
        // SAFETY: No command parsing has intervened.
        (prefix, unsafe { strlen(prefix) })
    } else {
        (core::ptr::null(), 0)
    }
}

/// # Safety
/// The engine thread must own a populated name list; no scan may replace
/// the array during qsort.
unsafe fn sort_name_list() {
    // SAFETY: The scanner maintains a bounded initialized prefix.
    let count = unsafe { LISTNAME_COUNT };
    if count > 1 {
        // SAFETY: COM_StrCompare compares exactly the C string pointer
        // elements of that prefix, never retaining or modifying them.
        unsafe {
            qsort((&raw mut LISTNAMES).cast(), count as usize, PTR_SIZE, COM_StrCompare);
        }
    }
}

/// The shared tail of maplist/skies/games: nothing found, else sort and show.
///
/// # Safety
/// The command owns the current scan. `empty_msg` takes no arguments;
/// `found_fmt` takes a single C int.
unsafe fn show_name_list(empty_msg: &CStr, found_fmt: &CStr) {
    // SAFETY: This is the active command's list, read before printing.
    let count = unsafe { LISTNAME_COUNT };
    if count == 0 {
        // SAFETY: The supplied empty-list format takes no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, empty_msg.as_ptr()); }
        return;
    }
    // SAFETY: The count matches the single %d format. Re-read the list
    // after printing, without retaining any pointer to a list entry.
    unsafe {
        CON_Printf(PRINT_NORMAL, found_fmt.as_ptr(), count);
        sort_name_list();
    }
    if crate::CLIENT {
        // SAFETY: The renderer consumes the current live prefix synchronously.
        unsafe { Con_ShowList(LISTNAME_COUNT, (&raw const LISTNAMES).cast()); }
    }
    // SAFETY: The command has finished using the shared list.
    unsafe {
        CON_Printf(PRINT_NORMAL, c"\n".as_ptr());
        FS_FreeNameList();
    }
}

/// `FS_Maplist_f`
///
/// # Safety
/// Dispatch on the engine thread with live arguments and exclusive scan storage.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_Maplist_f() {
    // SAFETY: The command prefix stays live through the synchronous scan.
    let (prefix, pre_len) = unsafe { cmd_prefix_arg() };
    // SAFETY: Both path fragments are static, and the command owns the list.
    unsafe { fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, pre_len); }
    // SAFETY: The result format consumes exactly one count.
    unsafe { show_name_list(c"No maps found.\n\n", c"Found %d maps:\n\n"); }
}

/// `FS_BuildMapList` -- the scan maplist and randmap already do, exposed so
/// the maps browser menu can drive it too (uhexen2-a5nn.13).  The names live
/// in the shared scan storage until FS_FreeNameList or the next scan.
///
/// # Safety
/// Own the shared scan storage on the filesystem thread. `prefix` must
/// be null or a C string that survives replacement of the previous list.
#[no_mangle]
pub unsafe extern "C" fn FS_BuildMapList(prefix: *const c_char) -> c_int {
    // SAFETY: prefix_len accepts the same nullable prefix as the scanner.
    let len = unsafe { prefix_len(prefix) };
    // SAFETY: Both static path components and the prefix outlive the scan.
    unsafe { fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, len); }
    // SAFETY: The completed list remains owned by this command.
    unsafe {
        sort_name_list();
        LISTNAME_COUNT
    }
}

/// `FS_MapListName`
///
/// # Safety
/// Read on the scan-owning thread. A non-null result is borrowed only
/// until the next scan or FS_FreeNameList.
#[no_mangle]
pub unsafe extern "C" fn FS_MapListName(i: c_int) -> *const c_char {
    // SAFETY: The shared count describes the live prefix on this thread.
    if i < 0 || i >= unsafe { LISTNAME_COUNT } {
        return core::ptr::null();
    }
    // SAFETY: No callbacks intervene between the bounds check and access.
    unsafe { LISTNAMES[i as usize] }
}

/// `FS_GetMapTitle` -- the worldspawn "message" key of maps/<name>.bsp, which
/// is what the maps browser lists instead of a filename.
///
/// # Safety
/// Run with live filesystem state. `mapname` is null or a readable C string;
/// non-null `out` must provide `outsize` disjoint writable bytes.
#[no_mangle]
pub unsafe extern "C" fn FS_GetMapTitle(
    mapname: *const c_char,
    out: *mut c_char,
    outsize: usize,
) -> c_int {
    let mut path = [0 as c_char; MAX_QPATH];
    let mut buf = [0u8; 8192];

    if out.is_null() || outsize == 0 {
        return 0;
    }
    // SAFETY: A nonempty output has at least its terminator slot.
    unsafe { out.write(0); }
    // SAFETY: The non-null input has a readable first byte.
    if mapname.is_null() || unsafe { *mapname } == 0 {
        return 0;
    }

    // SAFETY: The only %s is the caller's string. The private handle
    // contains only nullable pointers and integers, all valid at zero.
    let mut fh: FSHandleC = unsafe { core::mem::zeroed() };
    // SAFETY: Formatting terminates the local path before opening it.
    let opened = unsafe {
        q_snprintf(path.as_mut_ptr(), path.len(), c"maps/%s.bsp".as_ptr(), mapname);
        FS_OpenFileHandle_Silent(path.as_ptr(), &mut fh, core::ptr::null_mut())
    };
    if opened < 0 {
        return 0;
    }

    let mut header = core::mem::MaybeUninit::<DHeaderC>::uninit();
    let size = core::mem::size_of::<DHeaderC>();
    // SAFETY: The private handle is open and the header storage has size bytes.
    let read = unsafe { FS_fread(header.as_mut_ptr().cast(), 1, size, &mut fh) };
    let mut got = 0;
    if read == size {
        // SAFETY: The entire header was read; all bit patterns of its
        // contiguous integer fields are valid.
        let header = unsafe { header.assume_init_ref() };
        if let Some((ofs, len)) = game_data::entities(header, buf.len() - 1) {
            // SAFETY: The handle is still open and the validated read length
            // is bounded by the local buffer, even for a malformed BSP.
            unsafe {
                if FS_fseek(&mut fh, ofs as c_long, SEEK_SET) == 0 {
                    got = FS_fread(buf.as_mut_ptr().cast(), 1, len, &mut fh);
                }
            }
        }
    }
    // SAFETY: Every successful open is closed once, including short headers.
    unsafe { FS_fclose(&mut fh); }
    let Some(title) = game_data::fs_map_title(&buf[..got]) else {
        return 0;
    };
    let n = title.len().min(outsize - 1);
    // SAFETY: The disjoint caller buffer has room for n bytes and the NUL.
    // Do not form a reference to potentially uninitialized output bytes.
    unsafe {
        core::ptr::copy_nonoverlapping(title.as_ptr(), out.cast(), n);
        out.add(n).write(0);
    }
    (n != 0) as c_int
}

/// `FS_RandMap_f` -- pick one of the installed maps and start it.
///
/// # Safety
/// Dispatch on the engine thread with live command and filesystem state
/// and exclusive use of the shared scan list.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_RandMap_f() {
    // SAFETY: The command owns its arguments until the scan returns.
    let (prefix, pre_len) = unsafe { cmd_prefix_arg() };
    // SAFETY: The static fragments and prefix are live, and the list is ours.
    unsafe { fs_scan_files(c"maps".as_ptr(), c".bsp".as_ptr(), prefix, pre_len); }
    // SAFETY: No call has intervened since the scan.
    let count = unsafe { LISTNAME_COUNT };
    if count == 0 {
        // SAFETY: Literal format without substitutions.
        unsafe { CON_Printf(PRINT_NORMAL, c"No maps found.\n".as_ptr()); }
        return;
    }

    // rand() is never seeded anywhere in this engine, and the callers that
    // matter -- cl_tent.c's debris angles and everything downstream of the
    // gamecode's RNG -- are written against that determinism.  Seeding it from
    // a console command would change all of them; mix the clock in locally
    // instead, so two randmaps in one session differ and nothing else is
    // touched.
    // SAFETY: Sample the engine's RNG and clock on their owner thread.
    let (random, time) = unsafe { (rand() as c_uint, Sys_DoubleTime()) };
    let which = game_data::random_map(random, time, count);
    // SAFETY: The nonempty list has this index and the format takes one name.
    unsafe {
        CON_Printf(PRINT_NORMAL, c"Starting map %s...\n".as_ptr(), LISTNAMES[which as usize]);
    }
    // SAFETY: Reacquire the entry after printing; do not retain a pointer
    // across the callback. va's temporary is consumed immediately.
    let name = unsafe { FS_MapListName(which) };
    if !name.is_null() {
        // SAFETY: The live name is terminated and the buffer copies its input.
        unsafe { Cbuf_AddText(va(c"map %s\n".as_ptr(), name)); }
    }
    // SAFETY: The queued command no longer depends on the scan storage.
    unsafe { FS_FreeNameList(); }
}

/// `FS_Skies_f` -- the skyboxes `sky` will accept.  gl_sky.c's suf[] and its
/// two search directories are restated because quakefs.c is renderer-
/// independent and is also compiled into the software client, which has no
/// gl_sky.c to extern them from.
///
/// # Safety
/// Dispatch with stable command arguments and exclusive use of the scan list.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_Skies_f() {
    // SAFETY: This command owns the prefix throughout all suffix scans.
    let (prefix, pre_len) = unsafe { cmd_prefix_arg() };
    game_data::skyboxes(|dir, suffix, reset| {
        // SAFETY: The scanner consumes each terminated suffix synchronously.
        unsafe {
            fs_scan_files_ex(dir.as_ptr(), suffix.as_ptr(), prefix, pre_len, reset as c_int);
        }
    });
    // SAFETY: The result format consumes exactly one count.
    unsafe { show_name_list(c"No skyboxes found.\n\n", c"Found %d skyboxes:\n\n"); }
}

/// `FS_Games_f` -- the same scan ListGames does, rendered to the console
/// instead of into a completion buffer; fillMatches returns early on a NULL
/// buffer, which is what makes passing NULL here safe.
///
/// # Safety
/// Dispatch on the engine thread with initialized roots and exclusive scan storage.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn FS_Games_f() {
    // SAFETY: The active command supplies the prefix through the scan.
    let (prefix, _) = unsafe { cmd_prefix_arg() };
    // SAFETY: A null destination requests the shared list only.
    unsafe { ListGames(prefix, core::ptr::null_mut(), 0); }
    // SAFETY: The nonempty format consumes the count as a C int.
    unsafe {
        show_name_list(c"No game directories found.\n\n", c"Found %d game directories:\n\n");
    }
}

/// `CheckRegistered` -- the pop.txt graphic has to be in the pak for the
/// registered features, and this verifies it byte for byte.
///
/// # Safety
/// Run on the filesystem thread with an initialized search path.
#[no_mangle]
pub unsafe extern "C" fn CheckRegistered() -> c_int {
    let mut check = [0u16; 128];
    // SAFETY: A handle consists only of integers and nullable pointers.
    let mut fh: FSHandleC = unsafe { core::mem::zeroed() };

    // Through the handle, not a raw FILE *: an install repacked as a .pk3
    // keeps pop.lmp in a deflated entry, and FS_OpenFile hands back a NULL
    // FILE * for those.  Reading it the old way silently demoted a registered
    // install to shareware.
    // SAFETY: The literal is terminated and the handle is uniquely owned.
    if unsafe { FS_OpenFileHandle(c"gfx/pop.lmp".as_ptr(), &mut fh, core::ptr::null_mut()) } < 0 {
        return -1;
    }

    let size = core::mem::size_of_val(&check);
    // SAFETY: This open handle is consumed exactly once. The local array
    // accepts size arbitrary bytes, including a short read.
    let got = unsafe {
        let got = FS_fread(check.as_mut_ptr().cast(), 1, size, &mut fh);
        FS_fclose(&mut fh);
        got
    };
    if got != size {
        return -1;
    }
    if !game_data::registered(&check) {
        // SAFETY: Literal format without substitutions.
        unsafe { CON_Printf(PRINT_TERMONLY, c"Corrupted data file\n".as_ptr()); }
        return -1;
    }
    0
}

/// Point the gamedir tracking back at data1, whose paths are the base ones.
///
/// # Safety
/// The switch owns the filesystem globals and both host roots are live.
unsafe fn fs_gamedir_data1() {
    // SAFETY: The static name fits the exclusive MAX_QPATH tracking buffer.
    unsafe {
        qerr_strlcpy(c"Host_Game_f".as_ptr(), 3471,
            (&raw mut fs_gamedir_nopath).cast(), c"data1".as_ptr(), MAX_QPATH);
    }
    for (base, dest) in [
        (MAKEPATH_BASEDIR, &raw mut FS_GAMEDIR),
        (MAKEPATH_USERBASE, &raw mut FS_USERDIR),
    ] {
        // SAFETY: Each selected root is initialized and each corresponding
        // destination has MAX_OSPATH writable slots.
        unsafe {
            FS_MakePath_BUF(base, core::ptr::null_mut(), dest.cast(), MAX_OSPATH, c"data1".as_ptr());
        }
    }
}

/// The longest list `game` reports, and the most directories it takes.
const FS_GAMENAMES_LEN: usize = 1024;
const FS_GAME_MAXDIRS: usize = 16;

mod game_switch {
    #![forbid(unsafe_code)]

    use super::{
        c_char, c_int, CStr, SearchPathC, FS_GAMENAMES_LEN, FS_GAME_MAXDIRS, MAX_OSPATH, MAX_QPATH,
    };

    pub(super) fn mounted_names<'a>(
        paths: impl Iterator<Item = &'a SearchPathC>,
    ) -> impl Iterator<Item = &'a [c_char]> {
        let mut names: [Option<&[c_char; MAX_OSPATH]>; 32] = [None; 32];
        let mut ids = [0; 32];
        let mut n = 0;
        for s in paths {
            if s.pack.is_null() && s.zip.is_null() && s.path_id != 0 && !ids[..n].contains(&s.path_id) {
                ids[n] = s.path_id;
                names[n] = Some(&s.filename);
                n += 1;
                if n == names.len() {
                    break;
                }
            }
        }
        names.into_iter().take(n).rev().flatten().map(|path| {
            // COM_SkipPath: everything after the last separator.
            let end = path.iter().position(|&c| c == 0).unwrap_or(path.len());
            path[..end].rsplit(|&c| matches!(c as u8, b'/' | b'\\')).next().unwrap()
        })
    }

    // Both the requested and mounted lists use strlcat's truncation and
    // separator rules. The C output need not have been initialized.
    pub(super) fn join_names<'a>(
        names: impl Iterator<Item = &'a [u8]>,
        mut write: impl FnMut(usize, c_char),
    ) {
        let mut used = 0;
        for name in names {
            if used == FS_GAMENAMES_LEN - 1 {
                break;
            }
            if used != 0 {
                write(used, b';' as c_char);
                used += 1;
            }
            for &byte in name.iter().take(FS_GAMENAMES_LEN - 1 - used) {
                write(used, byte as c_char);
                used += 1;
            }
        }
        write(used, 0);
    }

    pub(super) fn gamecode<'a>(
        argc: c_int,
        argv: impl Fn(c_int) -> &'a CStr,
    ) -> Result<Option<&'static CStr>, ()> {
        if argc != 4 || argv(2) != c"-gamecode" {
            return Ok(None);
        }
        let dir = argv(1).to_bytes();
        if !dir.eq_ignore_ascii_case(b"data1") && !dir.eq_ignore_ascii_case(b"portals") {
            return Ok(None);
        }
        Ok(Some(match argv(3).to_bytes() {
            b"0" => c"sv_gamecode 0\n",
            b"1" => c"sv_gamecode 1\n",
            b"2" => c"sv_gamecode 2\n",
            b"3" => c"sv_gamecode 3\n",
            _ => return Err(()),
        }))
    }

    pub(super) enum DirError {
        Invalid,
        TooMany,
        NoPortals,
    }

    pub(super) fn dir_name(slot: &[u8; MAX_QPATH]) -> &CStr {
        CStr::from_bytes_until_nul(slot).unwrap()
    }

    pub(super) fn game_dirs<'a>(
        dirs: &mut [[u8; MAX_QPATH]; FS_GAME_MAXDIRS],
        argc: c_int,
        argv: impl Fn(c_int) -> &'a CStr,
        nonzero: impl Fn(&CStr) -> bool,
        has_portals: impl Fn() -> bool,
    ) -> Result<usize, DirError> {
        let mut ndirs = 0;
        let mut legacy_portals = false;
        for pri in 0..2 {
            for i in 1..argc {
                let p = argv(i);
                let arg = p.to_bytes();
                if i > 1 && !arg.is_empty() && arg.iter().all(u8::is_ascii_digit) {
                    if pri == 0 && nonzero(p) {
                        legacy_portals = true;
                    }
                    continue;
                }
                let arg = if arg.is_empty() { &b"data1"[..] } else { arg };
                let name = if pri == 0 {
                    let Some(name) = arg.strip_prefix(b"-") else { continue };
                    name
                } else if arg.starts_with(b"-") {
                    continue;
                } else {
                    arg
                };

                // ':' too: on Windows "C:foo" is a drive-relative path.
                if name.is_empty()
                    || name == b"."
                    || name.windows(2).any(|w| w == b"..")
                    || name.iter().any(|&c| c == b'/' || c == b'\\' || c == b':')
                    || name.len() >= MAX_QPATH
                {
                    return Err(DirError::Invalid);
                }
                if name.eq_ignore_ascii_case(b"data1")
                    || dirs[..ndirs].iter().any(|d| dir_name(d).to_bytes().eq_ignore_ascii_case(name))
                {
                    continue;
                }
                if ndirs == FS_GAME_MAXDIRS {
                    return Err(DirError::TooMany);
                }
                dirs[ndirs][..name.len()].copy_from_slice(name);
                dirs[ndirs][name.len()] = 0;
                ndirs += 1;
            }
        }
        // No command argument is needed once probing can call into the host.
        let mut portals_at = dirs[..ndirs]
            .iter()
            .position(|d| dir_name(d).to_bytes().eq_ignore_ascii_case(b"portals"));
        if portals_at.is_some() {
            if !has_portals() {
                return Err(DirError::NoPortals);
            }
        } else if legacy_portals && ndirs > 0 && ndirs < FS_GAME_MAXDIRS && has_portals() {
            portals_at = Some(ndirs);
            ndirs += 1;
        }
        if let Some(j) = portals_at {
            dirs[..=j].rotate_right(1);
            dirs[0][..8].copy_from_slice(b"portals\0");
        }
        Ok(ndirs)
    }
}

/// `FS_GameNames` -- what `game` reports, the way Ironwail's
/// COM_GetGameNames(true) does: data1, then every gamedir above it, bottom to
/// top, joined by ';' -- "data1;portals;mymod".  Read off the search path
/// rather than kept beside it, so -game at launch, the mission pack FS_Init
/// folds in and a runtime switch all report what is actually mounted.  Each
/// gamedir is one path_id (its basedir and userdir halves share it), and the
/// Quake PAK's path_id 0 is no gamedir.
///
/// # Safety
/// The engine thread must keep the search chain live and unchanged for
/// this call. `out` points to FS_GAMENAMES_LEN exclusive writable bytes
/// disjoint from the chain, not necessarily initialized by the C caller.
#[export_name = "FS_GameNames"]
unsafe extern "C" fn fs_game_names(out: *mut [c_char; FS_GAMENAMES_LEN]) {
    // SAFETY: The host owns a stable chain; no callbacks run during the walk.
    let mut search = unsafe { FS_SEARCHPATHS };
    let paths = core::iter::from_fn(|| {
        // SAFETY: Each non-null link points to a live node on that chain.
        let node = unsafe { search.as_ref()? };
        search = node.next;
        Some(node)
    });
    let names = game_switch::mounted_names(paths).map(|name| {
        // SAFETY: c_char is a byte with the same alignment and size as u8.
        unsafe { core::slice::from_raw_parts(name.as_ptr().cast(), name.len()) }
    });
    // SAFETY: Only uninitialized storage is assumed, and join_names writes
    // within the caller's FS_GAMENAMES_LEN slots including the terminator.
    let out = unsafe { &mut *out.cast::<[core::mem::MaybeUninit<c_char>; FS_GAMENAMES_LEN]>() };
    game_switch::join_names(names, |i, value| { out[i].write(value); });
}

/// Keep each fallible C callback below its own recovery point. A cancelled
/// disconnect or shutdown must not proceed to clearing or remounting.
///
/// # Safety
/// Dispatch from the live host thread with exclusive control of the client,
/// server and their memory. Do not keep client borrows across the reset.
#[cfg(any(feature = "net_loop_h2", not(feature = "engine_storage")))]
unsafe fn reset_client() -> crate::vm_callback::VmResult<()> {
    use crate::client_static::cls;
    #[cfg(not(feature = "engine_storage"))]
    use crate::vm_callback::invoke;
    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        fn CL_Disconnect();
    }
    #[cfg(feature = "engine_storage")]
    {
        // SAFETY: The current game is still mounted. Each host operation
        // completes or cancels before the next consumes the new state.
        unsafe {
            crate::host_config::Host_WriteConfiguration(c"config.cfg".as_ptr());
            crate::host_client_commands::disconnect()?;
            crate::host_shutdown::shutdown_server(1)?;
            crate::sv_main_spawn::clear_memory()?;
        }
    }
    #[cfg(not(feature = "engine_storage"))]
    {
        extern "C" {
            fn Host_WriteConfiguration(name: *const c_char);
            fn Host_ShutdownServer(crash: c_int);
            fn Host_ClearMemory();
        }
        // SAFETY: The standalone host supplies the same callbacks. Invoke
        // each fallible callback separately without borrowing host globals.
        unsafe {
            Host_WriteConfiguration(c"config.cfg".as_ptr());
            invoke(CL_Disconnect)?;
            Host_ShutdownServer(1);
            invoke(Host_ClearMemory)?;
        }
    }
    // SAFETY: Reacquire the demo stream after all teardown callbacks. A
    // remaining non-null stream belongs to cls and is closed exactly once.
    let demo = unsafe { cls.demofile };
    if !demo.is_null() {
        // SAFETY: No intervening callback has taken ownership of demo.
        unsafe {
            fclose(demo.cast());
            cls.demofile = core::ptr::null_mut();
        }
    }
    // SAFETY: The reset owns cls; demos is a fixed array of character arrays.
    unsafe {
        (&raw mut cls.demos).write_bytes(0, 1);
        cls.demonum = 0;
        cls.demorecording = 0;
        cls.demoplayback = 0;
        cls.timedemo = 0;
        cls.signon = 0;
    }
    Ok(())
}

/// # Safety
/// Run on the host thread with the new game mounted and the client ready
/// for reinitialization. No references into old client state may be live.
unsafe fn reload_client() -> crate::vm_callback::VmResult<()> {
    use crate::vm_callback::invoke;
    extern "C" {
        #[cfg(not(feature = "platform_web_soft"))]
        fn TexMgr_NewGame();
        fn Draw_ReInit();
        fn BGM_Stop();
        fn M_BuildBindList();
        fn IN_GyroNewGame();
    }
    // SAFETY: The host has initialized its dedicated flag.
    if !unsafe { crate::zone::dedicated() } {
        // SAFETY: The target supplies these callbacks for a running client.
        // Each has its own recovery point; stop at the first cancellation.
        unsafe {
            #[cfg(not(feature = "platform_web_soft"))]
            invoke(TexMgr_NewGame)?;
            invoke(Draw_ReInit)?;
            invoke(BGM_Stop)?;
            invoke(M_BuildBindList)?;
            invoke(IN_GyroNewGame)?;
        }
    }
    Ok(())
}

/// `Host_Game_f` -- "game" prints what is mounted; "game <dir> [<dir>...]"
/// switches to it.  Ironwail's COM_Game_f/COM_SwitchGame, adapted to Hexen
/// II: a "-name" argument is a mission pack and is mounted first, so "game
/// mymod -portals" runs mymod over Portal of Praevus.  portals is the base
/// for whatever sits above it, so it goes first wherever it is named.  The
/// old "game <dir> 1" is kept: a number after the first argument is the
/// portals flag, and adds portals only under a mod, and only where it is
/// installed, as it always did.  #1272.
///
/// # Safety
/// Dispatch a live command on the host thread with exclusive authority to
/// reset client/server memory and remount the filesystem. No caller may
/// retain references into command, client or filesystem state across it.
#[no_mangle]
#[allow(non_snake_case)]
unsafe extern "C" fn Host_Game_f() {
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut dirs = [[0u8; MAX_QPATH]; FS_GAME_MAXDIRS];
    let mut names = [0 as c_char; FS_GAMENAMES_LEN];
    let mut current = [0 as c_char; FS_GAMENAMES_LEN];
    if !crate::CLIENT {
        return;
    }
    // SAFETY: These queries access the active command before any teardown
    // or nested command parsing. Only owned names and static scripts escape.
    let argc = unsafe { Cmd_Argc() };
    // SAFETY: The parser requests only existing, terminated arguments and
    // consumes them before the campaign probe or any reporting callback.
    let argv = |i| unsafe { CStr::from_ptr(Cmd_Argv(i)) };
    let Ok(mut choice) = game_switch::gamecode(argc, argv) else {
        // SAFETY: Literal format without substitutions.
        unsafe { CON_Printf(PRINT_NORMAL, c"Invalid campaign gamecode\n".as_ptr()); }
        return;
    };
    let argc = if choice.is_some() { 2 } else { argc };

    // SAFETY: The mount list is stable and the local buffer has full capacity.
    unsafe { fs_game_names(&mut current); }
    if argc < 2 {
        // SAFETY: The report consumes the just-terminated local string.
        unsafe { CON_Printf(PRINT_NORMAL, c"\"game\" is \"%s\"\n".as_ptr(), current.as_ptr()); }
        return;
    }

    let result = game_switch::game_dirs(
        &mut dirs,
        argc,
        argv,
        // SAFETY: Retain the platform atoi semantics on a terminated digit string.
        |arg| unsafe { atoi(arg.as_ptr()) != 0 },
        // SAFETY: The old game is still mounted and the roots are live.
        || unsafe { FS_ProbeCampaigns(core::ptr::null_mut()) != 0 },
    );
    let ndirs = match result {
        Ok(n) => n,
        Err(error) => {
            use game_switch::DirError;
            let reason = match error {
                DirError::Invalid => c"gamedir should be a single directory name, not a path\n",
                DirError::TooMany => c"too many game directories\n",
                DirError::NoPortals => c"Portal of Praevus data not found\n",
            };
            // SAFETY: Each diagnostic is a literal with no format arguments.
            unsafe { CON_Printf(PRINT_NORMAL, reason.as_ptr()); }
            return;
        }
    };
    let requested = core::iter::once(c"data1".to_bytes())
        .chain(dirs[..ndirs].iter().map(|d| game_switch::dir_name(d).to_bytes()));
    game_switch::join_names(requested, |i, value| names[i] = value);

    // The top of the list: the gamedir, and the one a Quake mode is named by.
    let dir = dirs[..ndirs].last().map_or(c"data1", game_switch::dir_name).as_ptr();

    // already the current game?  A Quake mode's gamedir counts only with its
    // PAK mounted from where quake_path points now: `-game quake-cross`
    // starts with none, and a changed quake_path must take effect (#1176).
    // SAFETY: Both reports and the top directory are local C strings.
    // No reference to live mounts is held across the Quake check.
    if unsafe { q_strcasecmp(names.as_ptr(), current.as_ptr()) == 0
        && fs_quake_mount_current(dir)
    } {
        // SAFETY: The single %s consumes the local report.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"\"game\" is already \"%s\"\n".as_ptr(), current.as_ptr());
        }
        if let Some(choice) = choice {
            // SAFETY: The validated choice is a static, terminated command.
            unsafe { Cbuf_AddText(choice.as_ptr()); }
        }
        return;
    }

    // FS_Init's -game gate, at runtime too: only the full game runs modified
    // content.  hwsv is exempt, as it is from the startup check.  #171.
    if !crate::HWSV
        && ndirs > 0
        // SAFETY: The host owns the current installation flags.
        && (unsafe { gameflags } & (GAME_REGISTERED | GAME_REGISTERED_OLD)) == 0
    {
        // SAFETY: Literal format without substitutions.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"You must have the full version of Hexen II to play modified games\n".as_ptr());
        }
        return;
    }

    // A Quake mode's gamedir (#1176) runs alone: it is a whole game with its
    // own PAK, saves and config.cfg, not a layer over another one.
    // SAFETY: The top directory is terminated and owned by this command.
    let qmode = unsafe { FS_QuakeModeForGame(dir) };
    if ndirs > 1 {
        if let Some(d) = dirs[..ndirs].iter().map(game_switch::dir_name).find(|d| {
            // SAFETY: The parser copied and terminated all selected names.
            unsafe { FS_QuakeModeForGame(d.as_ptr()) != FS_QUAKE_NONE }
        }) {
            // SAFETY: The diagnostic consumes the local name synchronously.
            unsafe {
                CON_Printf(PRINT_NORMAL, c"\"%s\" is a Quake mode and runs on its own\n".as_ptr(), d.as_ptr());
            }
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
        // SAFETY: Consume the cvar string immediately; the returned PAKs
        // are privately owned until installed. qpath is local storage.
        qpaks = unsafe {
            fs_quake_open(Cvar_VariableString(c"quake_path".as_ptr()), qmode, &mut qpath)
        };
        if qpaks.count == 0 {
            return;
        }
        // SAFETY: The preview owns its open archives. Both userdir and
        // the parsed local name are terminated; path has full capacity.
        unsafe {
            if fs_quake_flavor_subdir(qmode, fs_quake_set_rerelease(&qpaks)).is_none() {
                q_snprintf(path.as_mut_ptr(), MAX_OSPATH, c"%s/%s".as_ptr(), (*host_parms).userdir, dir);
                Sys_mkdir(path.as_ptr(), 0);
            }
        }
    }
    // validate that every directory exists (data1 is never in the list)
    else {
        for d in &dirs[..ndirs] {
            let dir = d.as_ptr().cast::<c_char>();
            // FS_AddGameDirectory mounts both roots. -basedir moves
            // fs_basedir, not host_parms->basedir (uhexen2-5mhd).
            let mut exists = |root: *const c_char| {
                // SAFETY: The host roots and parsed name are live C strings;
                // the platform query consumes the formatted local path.
                unsafe {
                    q_snprintf(path.as_mut_ptr(), MAX_OSPATH, c"%s/%s".as_ptr(), root, dir);
                    Sys_FileType(path.as_ptr()) == FS_ENT_DIRECTORY
                }
            };
            // SAFETY: The host owns these initialized roots. Read userdir
            // only if the first lookup missed.
            if !exists(unsafe { fs_basedir_ptr() }) && !exists(unsafe { (*host_parms).userdir }) {
                // SAFETY: The %s argument is the local parsed name.
                unsafe { CON_Printf(PRINT_NORMAL, c"Game directory \"%s\" not found\n".as_ptr(), dir); }
                return;
            }
            // Quake's own data is not a Hexen II mod: mounted as one, its
            // gfx.wad replaces Hexen II's (#1238).  It is what quake_path is for.
            // SAFETY: Probe the host roots in order with the local name.
            if unsafe { FS_IsQuakeData(fs_basedir_ptr(), dir) != 0
                || FS_IsQuakeData((*host_parms).userdir, dir) != 0
            } {
                // SAFETY: Both %s arguments remain live through printing.
                unsafe {
                    CON_Printf(
                        PRINT_NORMAL,
                        c"\"%s\" holds Quake's data, not a Hexen II mod: %s\n".as_ptr(),
                        dir,
                        quake_data_hint(),
                    );
                }
                return;
            }
        }
    }

    // === FULL ENGINE RESET ===

    // save config to the old mod's directory, stop everything, flush the
    // memory, and drop the stale client state
    #[cfg(any(feature = "net_loop_h2", not(feature = "engine_storage")))]
    // SAFETY: No arguments or engine borrows survive validation.
    if unsafe { reset_client() }.is_err() {
        return;
    }

    // discard any pending commands from the old mod
    // SAFETY: Teardown succeeded and all command input has been consumed.
    unsafe { Cbuf_Clear(); }

    // Reset the filesystem back to the base game before adding new game
    // paths.  Unwind to fs_base_nomp_searchpaths, NOT fs_base_searchpaths:
    // the latter includes portals whenever the session was launched with
    // -game, and stopping there left pak3 on the path across every later
    // switch (uhexen2-5vb6).
    // SAFETY: The base mark survives the reset. Reacquire it after the
    // unwind instead of keeping a reference into the freed chain.
    unsafe {
        fs_unwind_searchpaths(FS_BASE_NOMP_SEARCHPATHS, 0);
        FS_BASE_SEARCHPATHS = FS_BASE_NOMP_SEARCHPATHS;
    }

    // The unwind above just took pak3/pak4 off the searchpath, so drop the
    // flag that says they are on it.  gameflags is accumulate-only except for
    // this one bit, and left stale it is fatal rather than cosmetic:
    // CL_ParseServerInfo calls CL_LoadInfoStrings whenever it is set, and that
    // Host_Errors on a missing infolist.txt in the middle of a map load
    // (uhexen2-lx4m).  It is re-set below when portals is genuinely re-added.
    // SAFETY: This command owns the post-unwind flags and cache.
    unsafe {
        gameflags &= !GAME_PORTALS;
        Cache_Flush();
    }

    // The Quake PAK follows the game: a Quake mode's gamedir mounts its own,
    // anything else gets the command line's back (usually none).  After the
    // reset above, so nothing still holds a model or sound from it.
    // SAFETY: The old mount is no longer referenced by the client.
    // Transfer only successfully opened archives, or restore the startup set.
    unsafe {
        if qmode != FS_QUAKE_NONE {
            fs_quake_install(&qpaks, qmode, qpath.as_ptr());
        } else {
            fs_quake_restore_startup();
        }
    }

    // mount them bottom to top.  portals under a mod is the base the mod
    // reads, so the base mark moves above it; portals alone does not.
    for (j, d) in dirs[..ndirs].iter().enumerate() {
        let name = game_switch::dir_name(d);
        let dir = name.as_ptr();
        let base_fs = name.to_bytes().eq_ignore_ascii_case(b"portals") as c_int;
        // SAFETY: The local name survives mounting and the host owns the chain.
        unsafe { fs_add_game_directory(dir, base_fs); }
        if base_fs != 0 && j + 1 < ndirs {
            // SAFETY: Read the new head only after mounting has completed.
            unsafe { FS_BASE_SEARCHPATHS = FS_SEARCHPATHS; }
        }
    }
    if ndirs == 0 {
        // SAFETY: Only the base mount remains and the host owns its paths.
        unsafe { fs_gamedir_data1(); }
    }

    // A game the client cannot run -- a gfx.wad without a lump it fetches by
    // name would be a Sys_Error in Draw_ReInit -- falls back to data1, with
    // a message, before anything loads from it (#1238).
    // SAFETY: The new paths are fully mounted for the synchronous WAD load.
    if ndirs > 0 {
        let why = unsafe { game_unusable() };
        if !why.is_null() {
            // SAFETY: The diagnostic and local name survive printing. The
            // switch still owns the search chain; restore the surviving
            // base mark and flags before restoring the startup PAKs.
            unsafe {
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
            }
            choice = None;
        }
    }

    // One mod's edict limit does not carry into the next (Ironwail's
    // COM_SwitchGame).  By name: the cvar is the server's (sv_main.c).
    // SAFETY: The host owns the cvar registry. A successful lookup stays
    // live until the setter; no pointer is used after its callbacks.
    unsafe {
        let edicts = Cvar_FindVar(c"max_edicts".as_ptr());
        if !edicts.is_null() && !(*edicts).default_string.is_null() {
            Cvar_SetQuick(edicts, (*edicts).default_string);
        }
    }

    // Reload the client's view of the new mod and hold the video mode across
    // the config exec that follows
    // SAFETY: The new paths (or fallback) are now ready for client callbacks.
    if unsafe { reload_client() }.is_err() {
        return;
    }
    // SAFETY: The live client owns video and command storage. Each
    // command is static or copied before the next engine call.
    unsafe {
        VID_Lock();
        Cbuf_AddText(c"unbindall\nunaliasall\n".as_ptr());
        Cbuf_AddText(Cmd_StartupScript());
        Cbuf_AddText(c"vid_unlock\n".as_ptr());
        if let Some(choice) = choice {
            Cbuf_AddText(choice.as_ptr());
        }
    }
    // SAFETY: Read the final mounts only after the callbacks. The local
    // result has full capacity and is terminated for the single %s.
    unsafe {
        fs_game_names(&mut names);
        CON_Printf(PRINT_NORMAL, c"\n\"game\" changed to \"%s\"\n".as_ptr(), names.as_ptr());
    }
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
/// (effects.rs quake_sample); the lava ball's r_exp3.wav is played by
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
#[forbid(unsafe_code)]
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
///
/// # Safety
/// Run on the filesystem thread with initialized directory buffers and a readable, terminated
/// `dir` independent of those buffers.
unsafe fn fs_quake_flavor_userdir(dir: *const c_char) {
    // SAFETY: dir is live and the mount flags are serialized by the caller.
    let (mode, rerelease) = unsafe { (FS_QuakeModeForGame(dir), FS_QUAKE_RERELEASE) };
    let Some(sub) = fs_quake_flavor_subdir(mode, rerelease) else {
        return;
    };
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut err: c_int = 0;
    // SAFETY: The destination spans MAX_OSPATH and sub is a static C string.
    unsafe {
        FS_MakePath_BUF(MAKEPATH_USERBASE, &mut err, path.as_mut_ptr(), MAX_OSPATH, sub.as_ptr());
    }
    if err != 0 {
        return;
    }
    // SAFETY: Success guarantees a terminator within path. Append in the remaining space.
    let (n, written) = unsafe {
        Sys_mkdir(path.as_ptr(), 0);
        let n = strlen(path.as_ptr());
        let written = q_snprintf(path[n..].as_mut_ptr(), MAX_OSPATH - n, c"/%s".as_ptr(), dir);
        (n, written)
    };
    if written as usize >= MAX_OSPATH - n {
        return;
    }
    // SAFETY: The joined path fits and is disjoint from both engine-owned buffers.
    unsafe {
        Sys_mkdir(path.as_ptr(), 0);
        if strcmp((&raw const FS_GAMEDIR).cast::<c_char>(), (&raw const FS_USERDIR).cast::<c_char>()) == 0 {
            q_strlcpy((&raw mut FS_GAMEDIR).cast::<c_char>(), path.as_ptr(), MAX_OSPATH);
        }
        q_strlcpy((&raw mut FS_USERDIR).cast::<c_char>(), path.as_ptr(), MAX_OSPATH);
    }
}

/// pak0 of `set` holds E2M1, which only the 2021 rerelease's does.
///
/// # Safety
/// Each counted slot must still name a loaded pack with an intact directory.
unsafe fn fs_quake_set_rerelease(set: &QuakePaks) -> bool {
    // SAFETY: The count guards the first loaded pack.
    set.count > 0 && unsafe { fs_quake_pack_has(set.pak[0], c"maps/e2m1.bsp") }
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
///
/// # Safety
/// Serialize this read with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeMode() -> c_int {
    // SAFETY: The engine thread owns this filesystem state.
    unsafe { FS_QUAKE_MODE }
}

/// `FS_QuakeRegistered` -- whether the mounted Quake PAKs are registered
/// Quake, by fs_quake_registered (Ironwail's COM_CheckRegistered test); false
/// when none is mounted.  What Quake's gamecode should read as `registered`.
///
/// # Safety
/// Serialize this read with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeRegistered() -> c_int {
    // SAFETY: The engine thread owns this filesystem state.
    (unsafe { FS_QUAKE_REGISTERED }) as c_int
}

/// `FS_QuakePak` -- the pak0 the mounted Quake PAKs came from, "" when none
/// is mounted.  localization.rs reads QuakeEX.kpf from beside its id1 (#1291).
#[no_mangle]
pub extern "C" fn FS_QuakePak() -> *const c_char {
    (&raw const FS_QUAKE_PAK).cast::<c_char>()
}

/// `FS_QuakeGeneration` -- bumped on every mount and unmount, so code that
/// caches something read from the PAK (the Quake palette) knows to reread it.
///
/// # Safety
/// Serialize this read with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeGeneration() -> c_uint {
    // SAFETY: The engine thread owns this filesystem state.
    unsafe { FS_QUAKE_GEN }
}

/// `FS_QuakeModeForGame` -- the mode a gamedir name selects, FS_QUAKE_NONE
/// for every other directory.
///
/// # Safety
/// A non-null `dir` must be a readable, terminated string.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeModeForGame(dir: *const c_char) -> c_int {
    if dir.is_null() {
        return FS_QUAKE_NONE;
    }
    // SAFETY: dir is non-null and terminated; all table names are static C strings.
    startup::mode_for_game(|name| unsafe { q_strcasecmp(dir, name.as_ptr()) == 0 })
}

/// The gamedir a mode plays in, from FS_QUAKE_GAMES.
#[forbid(unsafe_code)]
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
///
/// # Safety
/// A non-null `setting` must be a readable C string disjoint from `out`. Use the engine thread
/// for platform path lookups.
unsafe fn fs_quake_find(setting: *const c_char, out: &mut [c_char; MAX_OSPATH]) -> bool {
    // SAFETY: Short-circuit before touching a null setting.
    if setting.is_null() || unsafe { *setting } == 0 {
        return false;
    }
    // SAFETY: The setting is a live, nonempty C string.
    match unsafe { Sys_FileType(setting) } {
        FS_ENT_FILE => {
            // SAFETY: out has MAX_OSPATH slots and cannot overlap setting.
            unsafe { q_strlcpy(out.as_mut_ptr(), setting, MAX_OSPATH) };
            true
        }
        // SAFETY: The directory string remains live and out is distinct.
        FS_ENT_DIRECTORY => unsafe { quakestore::find_pak0(setting, out) },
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
#[forbid(unsafe_code)]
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
///
/// # Safety
/// The engine command line must be initialized and stable.
unsafe fn fs_quake_search() -> u32 {
    // SAFETY: Each option is a static C string and COM has a live argument table.
    let has = |flag: &CStr| unsafe { COM_CheckParm(flag.as_ptr()) != 0 };
    startup::search(
        [has(c"-steam"), has(c"-gog"), has(c"-epic") || has(c"-egs")],
        [has(c"-nosteam"), has(c"-nogog"), has(c"-noegs") || has(c"-noepic")],
    )
}

/// Where Quake may be when `quake_path` is unset, in order: its id1 beside
/// data1 in the Hexen II folder, then a Steam, GOG or Epic install (#1186).
/// Each is a directory fs_quake_find's search runs in.
///
/// # Safety
/// Run on the engine thread with the basedir, platform environment and command line
/// initialized.
unsafe fn fs_quake_default_dirs(dirs: &mut [quakestore::Candidate; FS_QUAKE_MAX_DEFAULTS]) -> usize {
    // SAFETY: The process roots and basedir outlive enumeration; dirs is caller-owned.
    unsafe { quakestore::candidates(FS_GetBasedir(), &quakestore::os_roots(), fs_quake_search(), dirs) }
}

/// Which Quake an unset `quake_path` takes when it finds both the original
/// and the 2021 rerelease, `quakestore::FLAVOR_*`.  Ironwail's switches
/// first (common.c COM_InitBaseDir: -prefremaster, -remaster or -remastered,
/// then -preforiginal or -original), and `fixed` says one decided; then
/// the `quake_flavor` cvar the Quake modes menu keeps in quakepath.cfg.  The
/// dedicated servers have no such cvar, so only the switches choose there.
///
/// # Safety
/// Use the engine thread after command-line and cvar initialization.
unsafe fn fs_quake_flavor(fixed: &mut bool) -> c_int {
    // SAFETY: Each flag is a C string and the engine's argument table is live.
    let has = |flag: &CStr| unsafe { COM_CheckParm(flag.as_ptr()) != 0 };
    *fixed = true;
    for flag in [c"-prefremaster", c"-remaster", c"-remastered"] {
        if has(flag) {
            return quakestore::FLAVOR_REMASTERED;
        }
    }
    for flag in [c"-preforiginal", c"-original"] {
        if has(flag) {
            return quakestore::FLAVOR_ORIGINAL;
        }
    }
    *fixed = false;
    // SAFETY: Cvar returns a terminated value (or the empty string), consumed before any callback.
    fs_quake_flavor_value(unsafe { CStr::from_ptr(Cvar_VariableString(c"quake_flavor".as_ptr())) }.to_bytes())
}

/// A `quake_flavor` value, `quakestore::FLAVOR_*`: Ironwail's button
/// labels, in any case; anything else has not been asked.  Pure, so
/// test_quake_flavor.py compiles it.
#[forbid(unsafe_code)]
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
///
/// # Safety
/// Serialize search state on the engine thread with live cvars, arguments and basedir. A non-
/// null `setting` must be a readable C string distinct from `out`.
unsafe fn fs_quake_locate(setting: *const c_char, out: &mut [c_char; MAX_OSPATH]) -> bool {
    let bytes: &[u8] = if setting.is_null() {
        &[]
    } else {
        // SAFETY: The non-null input is terminated and only borrowed to classify it.
        unsafe { CStr::from_ptr(setting) }.to_bytes()
    };
    // SAFETY: This lookup owns the last-search fields.
    unsafe {
        FS_QUAKE_FROM = quakestore::FROM_NONE;
        FS_QUAKE_FOUND = 0;
    }
    let found = match fs_quake_path_kind(bytes) {
        FS_QUAKE_PATH_UNSET => {
            let mut dirs = [quakestore::NO_CANDIDATE; FS_QUAKE_MAX_DEFAULTS];
            // SAFETY: Candidates fill at most dirs.len() entries; the engine owns the result fields.
            unsafe {
                let count = fs_quake_default_dirs(&mut dirs);
                let mut fixed = false;
                let flavor = fs_quake_flavor(&mut fixed);
                let mut seen = 0;
                FS_QUAKE_FROM = quakestore::pick(&dirs[..count], flavor, out, &mut seen);
                FS_QUAKE_FOUND = seen;
                return FS_QUAKE_FROM != quakestore::FROM_NONE;
            }
        }
        FS_QUAKE_PATH_RELATIVE => {
            let mut dir = [0 as c_char; MAX_OSPATH];
            // SAFETY: Both strings are live and independent of dir; only search a complete result.
            unsafe {
                let n = q_snprintf(
                    dir.as_mut_ptr(),
                    MAX_OSPATH,
                    c"%s/%s".as_ptr(),
                    FS_GetBasedir(),
                    setting,
                );
                (n as usize) < MAX_OSPATH && fs_quake_find(dir.as_ptr(), out)
            }
        }
        // SAFETY: An absolute path is nonempty, readable and disjoint from out.
        _ => unsafe { fs_quake_find(setting, out) },
    };
    if found {
        // SAFETY: The engine thread owns the result fields.
        unsafe { FS_QUAKE_FROM = quakestore::FROM_PATH };
    }
    found
}

/// Find the first renamed entry without reading uninitialized name padding.
///
/// # Safety
/// `pak` must be live and have `numfiles` initialized entry prefixes and metadata.
unsafe fn fs_quake_entry(pak: *const PackC, name: &CStr) -> Option<(c_int, c_int)> {
    // SAFETY: These fields describe the loader's contiguous retained entries.
    let (files, count) = unsafe { ((*pak).files, (*pak).numfiles as usize) };
    let index = startup::entry(count, |i| {
        // SAFETY: The loader initializes through the first NUL, not the whole name.
        // The cursor is bounded by count and strcmp only reads the live prefix.
        unsafe { strcmp((&raw const (*files.add(i)).name).cast(), name.as_ptr()) == 0 }
    })?;
    // SAFETY: Only a matching index in the retained directory can be returned.
    unsafe {
        let entry = files.add(index);
        Some(((*entry).filepos, (*entry).filelen))
    }
}

/// Does a pak loaded for a Quake mode hold `name` (already renamed)?
///
/// # Safety
/// `pak` must still own its loaded directory.
unsafe fn fs_quake_pack_has(pak: *const PackC, name: &CStr) -> bool {
    // SAFETY: The directory remains intact throughout the lookup.
    unsafe { fs_quake_entry(pak, name) }.is_some()
}

/// Release a loaded pack and its directory.
///
/// # Safety
/// The caller relinquishes exclusive ownership of this live pack. No lookup may
/// use it during teardown or afterward, even if the node is still being unlinked.
unsafe fn fs_free_pack(pak: *mut PackC) {
    // SAFETY: Only this pack owns the open handle and malloc-backed entries.
    unsafe {
        fclose((*pak).handle);
        free((*pak).files.cast::<c_void>());
    }
    // SAFETY: Free the embedded hash before returning the pack to its zone.
    unsafe {
        Hash_Free(&raw mut (*pak).hash);
        Z_Free(pak.cast::<c_void>());
    }
}

/// Release a ZIP and its directory.
///
/// # Safety
/// `zip` is a live, exclusively owned archive with no outstanding users. The
/// caller must discard its search node and not use the archive again.
unsafe fn fs_free_zip(zip: *mut ZipPackC) {
    // SAFETY: End the live reader before closing the file backing it.
    unsafe {
        mz_zip_reader_end(&raw mut (*zip).archive);
        fclose((*zip).handle);
    }
    // SAFETY: Match the loader's directory, hash and zone allocation domains.
    unsafe {
        free((*zip).files.cast::<c_void>());
        Hash_Free(&raw mut (*zip).hash);
        Z_Free(zip.cast::<c_void>());
    }
}

/// Free a set that never reached the search path.
///
/// # Safety
/// All counted packs must be live, distinct and exclusively owned by this set.
unsafe fn fs_quake_free_paks(set: &mut QuakePaks) {
    for pak in &set.pak[..set.count] {
        // SAFETY: Each counted pack is released exactly once before the count is reset.
        unsafe { fs_free_pack(*pak) };
    }
    set.count = 0;
}

/// `pak<n>.pak`, or `PAK<n>.PAK` when `upper`, into `out`; the length.
/// Pure, so test_quake_modes.py compiles it.
#[forbid(unsafe_code)]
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
#[forbid(unsafe_code)]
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
#[forbid(unsafe_code)]
fn fs_quake_pak0_dir(path: &[u8]) -> Option<usize> {
    let cut = path.iter().rposition(|&c| c == b'/' || c == b'\\').map_or(0, |i| i + 1);
    if path[cut..].eq_ignore_ascii_case(b"pak0.pak") {
        Some(cut)
    } else {
        None
    }
}

/// Load the PAKs after the pak0 at `path` into `set`, for `mode`.
///
/// # Safety
/// On the filesystem thread, pass an owned set containing only pak0 and its NUL-terminated
/// path. No other code may access the new packs before installation.
unsafe fn fs_quake_add_siblings(set: &mut QuakePaks, path: *const c_char, mode: c_int) {
    // SAFETY: The caller supplies a terminated path; copy its prefix before callbacks.
    let bytes = unsafe { CStr::from_ptr(path) }.to_bytes();
    let Some(cut) = fs_quake_pak0_dir(bytes) else {
        return;
    };
    let mut file = [0u8; MAX_OSPATH];
    if cut >= file.len() {
        return;
    }
    file[..cut].copy_from_slice(&bytes[..cut]);
    let stop = fs_quake_scan(FS_QUAKE_MAX_PAKS, |name| {
        if !startup::sibling(&mut file, cut, name) {
            return QuakeScan::Missing;
        }
        let path = file.as_ptr().cast::<c_char>();
        // SAFETY: The NUL-terminated sibling is private to this scan and not retained.
        if unsafe { Sys_FileType(path) } != FS_ENT_FILE {
            return QuakeScan::Missing;
        }
        // SAFETY: Same stable stack path, and the engine's pack allocator is live.
        let pak = unsafe { fs_load_pack_file(path, 0, 0, mode, None) };
        if pak.is_null() {
            return QuakeScan::Unusable;
        }
        set.pak[set.count] = pak;
        set.count += 1;
        QuakeScan::Mounted
    });
    if stop == FS_QUAKE_MAX_PAKS {
        // SAFETY: The static format takes one promoted C integer.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"Quake modes read pak0 to pak%d; any later PAK is not mounted\n".as_ptr(),
                (FS_QUAKE_MAX_PAKS - 1) as c_int,
            );
        }
    }
}

/// pak0 at `path`, then its siblings: what -quakemaps and quake_path mount.
/// Empty when pak0 itself does not load.
///
/// # Safety
/// Run on the engine thread with the pack loader initialized. `path` must remain a readable C
/// string during loading. Install or release the returned packs exactly once.
unsafe fn fs_quake_load_paks(path: *const c_char, mode: c_int) -> QuakePaks {
    let mut set = QuakePaks::none();
    // SAFETY: The caller keeps the path and loader live.
    let pak0 = unsafe { fs_load_pack_file(path, 0, 0, mode, None) };
    if !pak0.is_null() {
        set.pak[0] = pak0;
        set.count = 1;
        // SAFETY: Only pak0 is present, exclusively owned by this set.
        unsafe { fs_quake_add_siblings(&mut set, path, mode) };
    }
    set
}

/// Registered Quake, as Ironwail's COM_CheckRegistered decides it: id's
/// gfx/pop.lmp, byte for byte, in a PAK of the set (registered PAK1 has it,
/// shareware PAK0 does not).  The mode filter keeps it as quake/gfx/pop.lmp,
/// so Hexen II's own CheckRegistered never sees it.
///
/// # Safety
/// All counted packs must be live with intact directories and seekable handles reserved for
/// this operation.
unsafe fn fs_quake_registered(set: &QuakePaks) -> bool {
    startup::registered(&set.pak[..set.count], |pak, check| {
        // SAFETY: The caller keeps each directory live while its first match is found.
        let Some((pos, len)) = (unsafe { fs_quake_entry(pak, c"quake/gfx/pop.lmp") }) else {
            return false;
        };
        let bytes = core::mem::size_of_val(check);
        if (len as usize) < bytes {
            return false;
        }
        // SAFETY: The pack owns the stream; check spans the requested writable byte count.
        unsafe {
            let handle = (*pak).handle;
            fseek(handle, pos as c_long, SEEK_SET) == 0
                && fread(check.as_mut_ptr().cast(), 1, bytes, handle) == bytes
        }
    })
}

/// The modes that run on the 2021 rerelease's id1 (#1191): all four.  Quake
/// maps runs Hexen II's gamecode on the rerelease's maps.  The other three
/// run its progs.dat, whose `$' text, builtins and quad and pent lights the
/// Quake VM has had since #1291.  A mode added later is refused until it is
/// named here.  Pure, so test_quake_rerelease.py compiles it.
#[forbid(unsafe_code)]
fn fs_quake_rerelease_supports(mode: c_int) -> bool {
    matches!(mode, FS_QUAKE_MAPS | FS_QUAKE_PROGS | FS_QUAKE_CROSS | FS_QUAKE_PLAYER)
}

/// `FS_QuakeRereleaseSupports` -- whether `mode` runs on the 2021
/// rerelease's id1, so the menu can tell which modes a FS_QUAKE_PROBE_RERELEASE
/// leaves usable.
#[no_mangle]
pub extern "C" fn FS_QuakeRereleaseSupports(mode: c_int) -> c_int {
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
#[forbid(unsafe_code)]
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
///
/// # Safety
/// Use the engine thread with mounted base data. `setting` is null or a readable C string
/// disjoint from `out`; the caller must install or release any returned set.
unsafe fn fs_quake_load(
    setting: *const c_char,
    mode: c_int,
    out: &mut [c_char; MAX_OSPATH],
) -> (QuakePaks, c_int) {
    let mut set = QuakePaks::none();
    // SAFETY: The setting and destination satisfy the lookup contract.
    if !unsafe { fs_quake_locate(setting, out) } {
        // SAFETY: A non-null input is still valid on the miss path.
        let unset = setting.is_null() || unsafe { *setting } == 0;
        let result = if unset { FS_QUAKE_PROBE_UNSET } else { FS_QUAKE_PROBE_MISSING };
        return (set, result);
    }
    // SAFETY: Successful location left a terminated path in out.
    let pak = unsafe { fs_load_pack_file(out.as_ptr(), 0, 0, mode, None) };
    if pak.is_null() {
        return (set, FS_QUAKE_PROBE_NOT_QUAKE);
    }
    // SAFETY: pak is newly loaded and remains owned here until after the verdict.
    let verdict = fs_quake_pak0_verdict(mode, |name| unsafe { fs_quake_pack_has(pak, name) });
    if verdict != FS_QUAKE_PROBE_OK {
        // SAFETY: The rejected pack was never published.
        unsafe { fs_free_pack(pak) };
        return (set, verdict);
    }
    set.pak[0] = pak;
    set.count = 1;
    // SAFETY: Only the validated pak0 is present; out is its stable path.
    unsafe { fs_quake_add_siblings(&mut set, out.as_ptr(), mode) };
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
///
/// # Safety
/// Call on the engine thread with a live filesystem. `setting` is null or a readable C string.
/// Non-null outputs must remain writable for `foundsize` chars and one aligned int
/// respectively, independent of engine state.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeProbe(
    setting: *const c_char,
    found: *mut c_char,
    foundsize: usize,
    is_registered: *mut c_int,
) -> c_int {
    let mut path = [0 as c_char; MAX_OSPATH];
    // A look, not a mount: opening the menu must not mark the game modified.
    // SAFETY: The engine thread owns the flags that a temporary mount can change.
    let flags = unsafe { gameflags };
    // SAFETY: The path is private and the caller supplies a valid setting.
    let (mut set, result) = unsafe { fs_quake_load(setting, FS_QUAKE_PROGS, &mut path) };
    // SAFETY: Publish this probe and restore the serialized flags before reporting it.
    unsafe {
        gameflags = flags;
        FS_QUAKE_PROBE_FROM = FS_QUAKE_FROM;
        FS_QUAKE_PROBE_FOUND = FS_QUAKE_FOUND;
    }
    if !is_registered.is_null() {
        // SAFETY: The output is writable and all loaded packs still belong to this probe.
        unsafe {
            *is_registered = fs_quake_registered(&set) as c_int;
        }
    }
    // SAFETY: No probe pack was mounted or handed to another owner.
    unsafe { fs_quake_free_paks(&mut set) };
    if !found.is_null() && foundsize > 0 {
        // fs_quake_find leaves its last miss in `path`
        let located = result != FS_QUAKE_PROBE_UNSET && result != FS_QUAKE_PROBE_MISSING;
        // SAFETY: The output spans foundsize and cannot overlap our private path.
        unsafe {
            q_strlcpy(found, if located { path.as_ptr() } else { c"".as_ptr() }, foundsize);
        }
    }
    result
}

/// `FS_QuakeFoundFrom` -- where the last FS_QuakeProbe found its PAK,
/// `FS_QUAKE_FROM_*`, so the menu can say "Found Quake (Steam)".
///
/// # Safety
/// Serialize this read with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeFoundFrom() -> c_int {
    // SAFETY: The engine thread owns this filesystem state.
    unsafe { FS_QUAKE_PROBE_FROM }
}

/// `FS_QuakeFlavors` -- which flavours the last FS_QuakeProbe's store search
/// found, `FS_QUAKE_FOUND_*`: both is when the menu asks which to play.
///
/// # Safety
/// Serialize this read with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeFlavors() -> c_int {
    // SAFETY: The engine thread owns this filesystem state.
    (unsafe { FS_QUAKE_PROBE_FOUND }) as c_int
}

/// `FS_QuakeFlavor` -- the flavour an unset quake_path takes when it finds
/// both, `FS_QUAKE_FLAVOR_*`; `fixed` (may be null) gets whether a
/// command-line switch chose it, which the menu cannot change.
///
/// # Safety
/// Call on the engine thread with live cvars and arguments. A non-null `fixed` must point to a
/// writable aligned int.
#[no_mangle]
pub unsafe extern "C" fn FS_QuakeFlavor(fixed: *mut c_int) -> c_int {
    let mut f = false;
    // SAFETY: The command line and cvars are live, and f is private to this call.
    let flavor = unsafe { fs_quake_flavor(&mut f) };
    if !fixed.is_null() {
        // SAFETY: The caller provides an aligned writable output.
        unsafe {
            *fixed = f as c_int;
        }
    }
    flavor
}

/// Does a PAK directory (`dir`, whole 64-byte entries) name Quake's E1M1 and
/// palette -- what fs_quake_load asks of any Quake mode's pak0?  Hexen II's
/// pak0 has the palette and no E1M1.  Pure, so test_quake_data_dir.py
/// compiles it.
#[forbid(unsafe_code)]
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
///
/// # Safety
/// Run on the engine thread. `root` and `dir` must be readable, terminated C strings.
#[no_mangle]
pub unsafe extern "C" fn FS_IsQuakeData(root: *const c_char, dir: *const c_char) -> c_int {
    let mut folder = [0 as c_char; MAX_OSPATH];
    let mut pak0 = [0 as c_char; MAX_OSPATH];
    // SAFETY: Both format arguments are live strings, distinct from the full-size output.
    let n = unsafe { q_snprintf(folder.as_mut_ptr(), MAX_OSPATH, c"%s/%s".as_ptr(), root, dir) };
    // SAFETY: Check only a successfully formatted and terminated path.
    if n < 0 || n as usize >= MAX_OSPATH || unsafe { Sys_FileType(folder.as_ptr()) } != FS_ENT_DIRECTORY {
        return 0;
    }
    // SAFETY: folder is terminated and the destination is separate.
    if !unsafe { quakestore::find_pak0(folder.as_ptr(), &mut pak0) } {
        return 0;
    }
    // SAFETY: The successful search returned a complete path.
    let handle = unsafe { fs_fopen(pak0.as_ptr(), c"rb".as_ptr()) };
    if handle.is_null() {
        return 0;
    }
    // This probe intentionally checks only the directory, not the member data.
    #[forbid(unsafe_code)]
    fn directory(header: PackHeaderC, got: usize) -> Option<(c_int, c_int)> {
        if got != core::mem::size_of::<PackHeaderC>() || !header.id.iter().map(|&c| c as u8).eq(*b"PACK") {
            return None;
        }
        let dirofs = little_long(header.dirofs);
        let dirlen = little_long(header.dirlen);
        let entsize = core::mem::size_of::<PackFileC>() as c_int;
        (dirofs >= 0 && dirlen > 0 && dirlen % entsize == 0 && dirlen <= MAX_FILES_IN_PACK * entsize)
            .then_some((dirofs, dirlen))
    }

    let mut header = PackHeaderC { id: [0; 4], dirofs: 0, dirlen: 0 };
    let mut quake = false;
    let size = core::mem::size_of::<PackHeaderC>();
    // SAFETY: The stream is open and the ABI-checked integer header accepts every bit pattern.
    let got = unsafe { fread((&raw mut header).cast(), 1, size, handle) };
    if let Some((dirofs, dirlen)) = directory(header, got) {
        // SAFETY: The stream is open; the validated offset fits a C long.
        if unsafe { fseek(handle, dirofs as c_long, SEEK_SET) } == 0 {
            // SAFETY: dirlen is positive and bounded by the maximum on-disk directory.
            let buf = unsafe { malloc(dirlen as usize) }.cast::<u8>();
            if !buf.is_null() {
                // SAFETY: The allocation spans dirlen bytes. Borrow only a full read,
                // then release it once after the slice's last use.
                unsafe {
                    if fread(buf.cast::<c_void>(), 1, dirlen as usize, handle) == dirlen as usize {
                        quake = fs_pak_dir_is_quake(core::slice::from_raw_parts(buf, dirlen as usize));
                    }
                    free(buf.cast::<c_void>());
                }
            }
        }
    }
    // SAFETY: This function owns the one successful open, including on short reads.
    unsafe { fclose(handle); }
    quake as c_int
}

/// Host_Game_f's half of fs_quake_load: the PAK, or a message and null.
///
/// # Safety
/// Use the engine thread with initialized cvars and filesystem. A non-null `setting` must stay
/// readable and terminated during lookup and diagnostics and must not overlap `out`. The
/// returned packs must be installed or freed once.
unsafe fn fs_quake_open(
    setting: *const c_char,
    mode: c_int,
    out: &mut [c_char; MAX_OSPATH],
) -> QuakePaks {
    // SAFETY: The caller supplies the setting and an independent output path.
    let (set, result) = unsafe { fs_quake_load(setting, mode, out) };
    match result {
        FS_QUAKE_PROBE_OK => {
            // SAFETY: The lookup source and successful output path are terminated strings.
            unsafe {
                CON_Printf(
                    PRINT_NORMAL,
                    c"Quake from %s: %s\n".as_ptr(),
                    quakestore::from_name(FS_QUAKE_FROM).as_ptr(),
                    out.as_ptr(),
                );
            }
            // Where Ironwail would have asked: say there was a choice.
            let mut fixed = false;
            // SAFETY: Only engine-owned flavor settings and a literal diagnostic are used.
            unsafe {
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
        }
        // The menu registers quake_path, so the dedicated servers have none.
        // SAFETY: The cvar table is live and the queried name is static.
        FS_QUAKE_PROBE_UNSET if unsafe { Cvar_FindVar(c"quake_path".as_ptr()) }.is_null() => {
            // SAFETY: The diagnostic is a static format with no arguments.
            unsafe {
                CON_Printf(
                    PRINT_NORMAL,
                    c"Quake modes need the client; use -quakemaps with -quakeprogs, -quakecross or -quakeplayer here\n"
                        .as_ptr(),
                );
            }
        }
        // SAFETY: The basedir is initialized and readable through the print.
        FS_QUAKE_PROBE_UNSET => unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"No Quake data: put Quake's id1 folder in %s, or set quake_path (no Steam, GOG or Epic Quake was found)\n".as_ptr(),
                FS_GetBasedir(),
            );
        },
        FS_QUAKE_PROBE_MISSING => {
            // SAFETY: MISSING means a non-null, nonempty setting, borrowed only for classification.
            let kind = fs_quake_path_kind(unsafe { CStr::from_ptr(setting) }.to_bytes());
            // SAFETY: The setting and engine basedir are live for their respective %s arguments.
            unsafe {
                if kind == FS_QUAKE_PATH_RELATIVE {
                    CON_Printf(
                        PRINT_NORMAL,
                        c"No PAK0.PAK at quake_path \"%s\" (relative to %s)\n".as_ptr(),
                        setting,
                        FS_GetBasedir(),
                    );
                } else {
                    CON_Printf(PRINT_NORMAL, c"No PAK0.PAK at quake_path \"%s\"\n".as_ptr(), setting);
                }
            }
        }
        _ => {
            let message = if result == FS_QUAKE_PROBE_RERELEASE {
                c"%s is the 2021 rerelease's, which this mode does not run (#1191); point quake_path at the original id1 with PAK0.PAK and PAK1.PAK\n"
            } else {
                c"%s is not Quake's PAK0.PAK (needs maps/e1m1.bsp, gfx/palette.lmp and progs.dat)\n"
            };
            // SAFETY: Both refusals follow successful location of a terminated path.
            unsafe { CON_Printf(PRINT_NORMAL, message.as_ptr(), out.as_ptr()) };
        }
    }
    set
}

/// Take every Quake PAK off the search path: pak0 and all after it.
///
/// # Safety
/// Run on the engine thread with exclusive mutation access to the live search list. Lookups
/// must have released pack resources; print callbacks must not mutate the list.
unsafe fn fs_quake_unmount() {
    // The searchpaths change: an open lookup batch starts over (#1225).
    // SAFETY: Invalidate cached pointers before the first list edit.
    unsafe { FS_LookupBatchInvalidate() };
    startup::retain_base(
        &raw mut FS_SEARCHPATHS,
        |link| {
            // SAFETY: link points to the head or to the next field of a retained node.
            unsafe {
                let search = *link;
                if search.is_null() {
                    return None;
                }
                Some((&raw mut (*search).next, (*search).path_id, !(*search).pack.is_null()))
            }
        },
        |link| {
            // SAFETY: This is the current Quake node and its live pack. Pass only
            // raw pointers through the print; unlink before releasing either object.
            unsafe {
                let search = *link;
                let pak = (*search).pack;
                sys_print1(c"Removed packfile %s\n".as_ptr(), (&raw const (*pak).filename).cast());
                *link = (*search).next;
                fs_free_pack(pak);
                Z_Free(search.cast::<c_void>());
            }
        },
    );
    // SAFETY: The engine thread owns these mount fields and all Quake nodes are gone.
    unsafe {
        FS_QUAKE_MODE = FS_QUAKE_NONE;
        FS_QUAKE_REGISTERED = false;
        FS_QUAKE_RERELEASE = false;
        FS_QUAKE_PAK[0] = 0;
        FS_QUAKE_GEN = FS_QUAKE_GEN.wrapping_add(1);
    }
}

/// Replace whatever Quake PAKs are mounted with `set`, for `mode`; `path` is
/// its pak0.  Below data1: ordinary gamedirs start at 1 and double, so 0 is
/// reserved for these archives and ED_LoadFromFile can identify their maps.
/// The last PAK goes first, so it overrides the ones before it, as each
/// COM_AddGameDirectory PAK does the last.
///
/// # Safety
/// Use the engine thread with exclusive mutation access and at least one permanent base node.
/// `set` transfers distinct, unmounted packs. `path` must be a readable C string independent of
/// the old mount and destination. Callbacks may not alter the list.
unsafe fn fs_quake_install(set: &QuakePaks, mode: c_int, path: *const c_char) {
    // SAFETY: The serialized list retains at least the base node after unmounting.
    unsafe { fs_quake_unmount() };
    // SAFETY: The engine thread owns the list head.
    let head = unsafe { FS_SEARCHPATHS };
    startup::append_paks(
        head,
        &set.pak[..set.count],
        |node| {
            // SAFETY: The base list is live and traversal stops at the first null next.
            let next = unsafe { (*node).next };
            (!next.is_null()).then_some(next)
        },
        |tail, pak| {
            // SAFETY: Z_Malloc supplies a fresh zeroed node or aborts. The tail
            // stays live and each pack transfers to exactly one new search node.
            unsafe {
                let search = Z_Malloc(core::mem::size_of::<SearchPathC>() as c_int, Z_MAINZONE)
                    .cast::<SearchPathC>();
                (*search).pack = pak;
                (*search).path_id = 0;
                (*tail).next = search;
                search
            }
        },
    );
    // SAFETY: Installed packs are still live. Publish their metadata and copy
    // the independent path into the full-sized engine buffer before printing.
    let is_registered = unsafe {
        FS_QUAKE_MODE = mode;
        FS_QUAKE_REGISTERED = fs_quake_registered(set);
        FS_QUAKE_RERELEASE = fs_quake_set_rerelease(set);
        q_strlcpy((&raw mut FS_QUAKE_PAK).cast::<c_char>(), path, MAX_OSPATH);
        FS_QUAKE_REGISTERED
    };
    let message = if is_registered {
        c"Quake: registered, %d PAK(s)\n"
    } else {
        c"Quake: shareware, %d PAK(s)\n"
    };
    // SAFETY: Both static formats take one C integer.
    unsafe { CON_Printf(PRINT_NORMAL, message.as_ptr(), set.count as c_int) };
}

/// Whether the mount matches what `game <dir>` would mount: always for a
/// gamedir that is no Quake mode, else that mode from quake_path's PAK.
///
/// # Safety
/// Use the engine thread with initialized mount and cvar state; `dir` is null or a readable C
/// string.
unsafe fn fs_quake_mount_current(dir: *const c_char) -> bool {
    // The searchpaths change: an open lookup batch starts over (#1225).
    // SAFETY: The engine thread owns the active batch.
    unsafe { FS_LookupBatchInvalidate() };
    // SAFETY: The caller guarantees a readable name when non-null.
    let mode = unsafe { FS_QuakeModeForGame(dir) };
    if mode == FS_QUAKE_NONE {
        return true;
    }
    let mut path = [0 as c_char; MAX_OSPATH];
    // SAFETY: The path cvar is stable during lookup; success yields two terminated paths.
    unsafe {
        FS_QUAKE_MODE == mode
            && fs_quake_locate(Cvar_VariableString(c"quake_path".as_ptr()), &mut path)
            && strcmp(path.as_ptr(), (&raw const FS_QUAKE_PAK).cast::<c_char>()) == 0
    }
}

/// Leaving a Quake mode's gamedir: back to what the command line asked for.
///
/// # Safety
/// The engine thread must own the live base list and startup argv storage. No outstanding users
/// may retain old pack resources or change the list in callbacks.
unsafe fn fs_quake_restore_startup() {
    // SAFETY: The startup path, when set, is a persistent argv string; the
    // engine thread serializes the current mode and terminated mounted path.
    let current = unsafe {
        FS_QUAKE_MODE == FS_QUAKE_STARTUP_MODE
            && (FS_QUAKE_STARTUP_PAK.is_null()
                || strcmp((&raw const FS_QUAKE_PAK).cast::<c_char>(), FS_QUAKE_STARTUP_PAK) == 0)
    };
    if current {
        return;
    }
    // SAFETY: No external users retain these resources.
    unsafe { fs_quake_unmount() };
    // SAFETY: The engine owns the persistent startup path.
    if unsafe { FS_QUAKE_STARTUP_PAK }.is_null() {
        return;
    }
    // SAFETY: The non-null startup path remains valid across mount changes.
    let set = unsafe { fs_quake_load_paks(FS_QUAKE_STARTUP_PAK, FS_QUAKE_STARTUP_MODE) };
    if set.count == 0 {
        // SAFETY: The startup path remains available for the %s argument.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"No usable Quake maps in %s\n".as_ptr(),
                FS_QUAKE_STARTUP_PAK,
            );
        }
        return;
    }
    // SAFETY: The fresh set transfers to the base list, using the same persistent path.
    unsafe { fs_quake_install(&set, FS_QUAKE_STARTUP_MODE, FS_QUAKE_STARTUP_PAK) };
}

//============================================================================
// FS_Init
//============================================================================

// Filesystem policy and traversal never dereference engine storage. Adapters
// provide bounded inputs or advance one live cursor at a time.
mod startup {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn mode_for_game(matches: impl Fn(&CStr) -> bool) -> c_int {
        FS_QUAKE_GAMES.into_iter().find(|(name, _)| matches(name))
            .map_or(FS_QUAKE_NONE, |(_, mode)| mode)
    }

    pub(super) fn search(only: [bool; 3], skip: [bool; 3]) -> u32 {
        let mut selected = 0;
        let mut excluded = 0;
        let stores = [quakestore::SEARCH_STEAM, quakestore::SEARCH_GOG, quakestore::SEARCH_EPIC];
        for (i, store) in stores.into_iter().enumerate() {
            if only[i] {
                selected |= store;
            }
            if skip[i] {
                excluded |= store;
            }
        }
        let search = if selected == 0 { quakestore::SEARCH_ALL } else { selected };
        search & !excluded
    }

    pub(super) fn sibling(file: &mut [u8], cut: usize, name: &[u8]) -> bool {
        let end = cut + name.len();
        if end >= file.len() {
            return false;
        }
        file[cut..end].copy_from_slice(name);
        file[end] = 0;
        true
    }

    pub(super) fn entry(count: usize, matches: impl Fn(usize) -> bool) -> Option<usize> {
        (0..count).find(|&index| matches(index))
    }

    pub(super) fn registered<T: Copy>(
        packs: &[T],
        mut read: impl FnMut(T, &mut [u16; 128]) -> bool,
    ) -> bool {
        packs.iter().any(|&pak| {
            let mut check = [0u16; 128];
            read(pak, &mut check) && (0..128).all(|i| POP[i] == big_short(check[i]))
        })
    }

    // Removing the current node changes the same link, so inspect it again.
    pub(super) fn retain_base<L: Copy>(
        mut link: L,
        mut inspect: impl FnMut(L) -> Option<(L, c_uint, bool)>,
        mut remove: impl FnMut(L),
    ) {
        while let Some((next, id, packed)) = inspect(link) {
            if id == 0 && packed {
                remove(link);
                continue;
            }
            link = next;
        }
    }

    pub(super) fn append_paks<N: Copy, P: Copy>(
        mut tail: N,
        packs: &[P],
        next: impl Fn(N) -> Option<N>,
        mut append: impl FnMut(N, P) -> N,
    ) {
        while let Some(node) = next(tail) {
            tail = node;
        }
        for &pak in packs.iter().rev() {
            tail = append(tail, pak);
        }
    }

    pub(super) fn totals(counts: impl Iterator<Item = u32>) -> (u32, u32) {
        counts.fold((0, 0), |(packs, files), n| (packs + 1, files + n))
    }

    // Con_Count: at most ten digits, three separators and the terminator.
    pub(super) fn format_count(files: u32, count: &mut [u8; 14]) -> &[u8] {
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
        &count[start..]
    }

    pub(super) fn installation_flags(mut flags: c_uint) -> c_uint {
        if (flags & GAME_REGISTERED0) != 0 && (flags & GAME_REGISTERED1) != 0 {
            flags |= GAME_REGISTERED;
        }
        if (flags & GAME_OEM0) != 0 && (flags & GAME_OEM2) != 0 {
            flags |= GAME_OEM;
        }
        if (flags & GAME_OLD_CDROM0) != 0 && (flags & GAME_OLD_CDROM1) != 0 {
            flags |= GAME_REGISTERED_OLD;
        }
        if (flags & GAME_OLD_OEM0) != 0 && (flags & GAME_OLD_OEM2) != 0 {
            flags |= GAME_OLD_OEM;
        }
        flags
    }

    pub(super) fn refusal(flags: c_uint) -> Option<&'static CStr> {
        // check for bad installations (mix'n'match data)
        let registered_bits = GAME_REGISTERED | GAME_REGISTERED_OLD;
        let demos = GAME_DEMO | GAME_OLD_DEMO;
        let oems = GAME_OEM0 | GAME_OLD_OEM0 | GAME_OEM2 | GAME_OLD_OEM2;
        if (flags & GAME_REGISTERED0 != 0 && flags & GAME_OLD_CDROM1 != 0)
            || (flags & GAME_REGISTERED1 != 0 && flags & GAME_OLD_CDROM0 != 0)
            || (flags & (GAME_OEM2 | GAME_OLD_OEM2) != 0 && flags & (registered_bits | demos) != 0)
            || (flags & (GAME_REGISTERED1 | GAME_OLD_CDROM1) != 0
                && flags & (demos | oems) != 0)
        {
            return Some(c"Bad Hexen II installation: mixed data from incompatible versions");
        }

        if ENABLE_OLD_DEMO == 0 && (flags & GAME_OLD_DEMO) != 0 {
            return Some(c"Old version of Hexen II demo isn't supported");
        }
        if ENABLE_OLD_RETAIL == 0
            && (flags & (GAME_OLD_CDROM0 | GAME_OLD_CDROM1 | GAME_OLD_OEM0 | GAME_OLD_OEM2)) != 0
        {
            return Some(c"You must patch your installation with Raven's 1.11 update");
        }
        None
    }

    pub(super) fn quake_mode(
        maps: c_int,
        cross: bool,
        progs: bool,
        player: bool,
    ) -> Result<c_int, &'static CStr> {
        if cross && maps == 0 {
            return Err(c"-quakecross requires -quakemaps <pak>");
        }
        if cross && progs {
            return Err(c"Choose either -quakecross or -quakeprogs");
        }
        if maps == 0 && progs {
            return Err(c"-quakeprogs requires -quakemaps <pak>");
        }
        // Mode 2 (#1174): the Quake player on Hexen II maps.
        if player {
            if maps == 0 {
                return Err(c"-quakeplayer requires -quakemaps <pak>");
            }
            if cross || progs {
                return Err(c"Choose one of -quakeplayer, -quakecross or -quakeprogs");
            }
            return Ok(FS_QUAKE_PLAYER);
        }
        Ok(if cross { FS_QUAKE_CROSS } else if progs { FS_QUAKE_PROGS } else { FS_QUAKE_MAPS })
    }

    pub(super) fn portals(
        flags: c_uint,
        has: impl Fn(&CStr) -> bool,
        has_arg: impl Fn(&CStr) -> bool,
    ) -> Result<bool, &'static CStr> {
        if has(c"-noportals") {
            return Ok(false);
        }
        let retail = flags & (GAME_REGISTERED | GAME_REGISTERED_OLD) != 0;
        if crate::HWSV {
            return Ok(retail);
        }
        let requested = has(c"-portals") || has(c"-missionpack") || has(c"-h2mp")
            || has_arg(c"-game") || has_arg(c"-mod");
        if requested && !retail {
            return Err(c"Portal of Praevus requires registered version of Hexen II");
        }
        Ok(requested)
    }
}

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
///
/// # Safety
/// Run on the engine thread after argument and base directory setup.
#[cfg(not(target_os = "emscripten"))]
unsafe fn fs_test_data_opt_in() -> bool {
    const MAGIC: &[u8] = b"HEXENWAIL SYNTHETIC TEST DATA 1\n";
    let mut path = [0 as c_char; MAX_OSPATH];
    let mut head = [0u8; MAGIC.len()];
    let mut err: c_int = 0;

    // SAFETY: The argument table and flags are initialized and serialized.
    if unsafe { COM_CheckParm(c"-testdata".as_ptr()) == 0 || gameflags != 0 } {
        return false;
    }
    // SAFETY: The base is live; the fixed path and error buffers are independent.
    unsafe {
        FS_MakePath_BUF(
            MAKEPATH_BASEDIR,
            &mut err,
            path.as_mut_ptr(),
            MAX_OSPATH,
            c"data1/hexenwail-testdata.txt".as_ptr(),
        );
    }
    if err != 0 {
        return false;
    }
    // SAFETY: Path construction succeeded and both strings are terminated.
    let f = unsafe { fs_fopen(path.as_ptr(), c"rb".as_ptr()) };
    if f.is_null() {
        return false;
    }
    // SAFETY: The stream is open and head has exactly the requested capacity.
    let got = unsafe { fread(head.as_mut_ptr().cast::<c_void>(), 1, head.len(), f) };
    // SAFETY: The stream belongs to this probe and is no longer needed.
    unsafe { fclose(f) };
    got == head.len() && head == *MAGIC
}
#[cfg(target_os = "emscripten")]
fn fs_test_data_opt_in() -> bool {
    false
}

/// Count only the final mounts, after mission pack rollback and -game.
///
/// # Safety
/// Serialize access to the live search path and all its archive metadata on the engine thread.
unsafe fn fs_report_packs() {
    // SAFETY: No callbacks occur while this cursor follows the live search list.
    let mut s = unsafe { FS_SEARCHPATHS };
    let counts = core::iter::from_fn(|| {
        if s.is_null() {
            return None;
        }
        // SAFETY: The current node and either optional archive are still mounted.
        unsafe {
            let node = s;
            s = (*node).next;
            let pack = (*node).pack;
            let zip = (*node).zip;
            Some(if !pack.is_null() {
                Some((*pack).numfiles as u32)
            } else if !zip.is_null() {
                Some((*zip).numfiles as u32)
            } else {
                None
            })
        }
    });
    let (packs, files) = startup::totals(counts.flatten());
    if packs == 0 {
        return;
    }

    let mut count = [0u8; 14];
    let digits = startup::format_count(files, &mut count);
    // SAFETY: The format receives a C unsigned and three terminated strings.
    unsafe {
        CON_Printf(
            PRINT_SYS,
            c"Loaded %u pack%s (%s file%s)\n".as_ptr(),
            packs,
            if packs == 1 { c"" } else { c"s" }.as_ptr(),
            digits.as_ptr().cast::<c_char>(),
            if files == 1 { c"" } else { c"s" }.as_ptr(),
        );
    }
}

/// # Safety
/// On Hexen II targets the initialized server protocol must be stable during this read.
unsafe fn old_protocol_requested() -> bool {
    // hwsv has no Hexen II protocol selector. Standalone filesystem
    // replays supply the same global as the original C session.
    #[cfg(feature = "sv_main_init")]
    use crate::server_client_h2::{sv_protocol, PROTOCOL_RAVEN_111};
    #[cfg(not(feature = "sv_main_init"))]
    const PROTOCOL_RAVEN_111: c_int = 18;
    #[cfg(not(feature = "sv_main_init"))]
    extern "C" { static sv_protocol: c_int; }
    // SAFETY: HWSV short-circuits before accessing the Hexen II server global.
    !crate::HWSV && unsafe { sv_protocol } == PROTOCOL_RAVEN_111
}

/// The operand of an option, if supplied. The raw pointer stays in argv storage.
///
/// # Safety
/// The engine's host parameters and argv must be initialized and stable. `i`
/// is zero or the positive index returned by COM_CheckParm for this argv.
unsafe fn fs_startup_arg(i: c_int) -> Option<*const c_char> {
    // SAFETY: host_parms is live and describes argc readable argv pointers.
    let argc = unsafe { (*host_parms).argc };
    if i == 0 || i >= argc - 1 {
        return None;
    }
    // SAFETY: The positive option index has a following element in argv.
    Some(unsafe { *(*host_parms).argv.add((i + 1) as usize) })
}

/// `FS_Init` -- the whole search path, in the C's order, because that order is
/// what gives the paths their meaning: data1 and its paks, then the checks
/// that decide whether this is a real installation at all, then the mission
/// pack, then hw for HexenWorld, and only then any -game/-mod override.
///
/// # Safety
/// Call once on the engine thread after host parameters, command line, zone,
/// cvars and command dispatch are initialized. Host directories and argv strings
/// must remain live throughout filesystem use. Callbacks must not mutate the
/// search list or retain resources while a mount is being rolled back.
#[no_mangle]
pub unsafe extern "C" fn FS_Init() {
    // SAFETY: The engine argument table is live and each flag is a C string.
    let parm = |flag: &CStr| unsafe { COM_CheckParm(flag.as_ptr()) };
    let has = |flag: &CStr| parm(flag) != 0;
    let client = crate::CLIENT;
    let info = if client { PRINT_SYS } else { PRINT_NORMAL };

    // SAFETY: The cvars, command names and target-specific callbacks all have static storage.
    unsafe {
        Cvar_RegisterVariable(&raw mut oem);
        Cvar_RegisterVariable(&raw mut registered);

        Cmd_AddCommand(c"path".as_ptr(), Some(fs_path_f));
        // The five client-only ones, behind the predicate: a command that exists
        // in one target and not another is observable through Cmd_Exists.
        if client {
            Cmd_AddCommand(c"maplist".as_ptr(), Some(FS_Maplist_f));
            Cmd_AddCommand(c"randmap".as_ptr(), Some(FS_RandMap_f));
            Cmd_AddCommand(c"skies".as_ptr(), Some(FS_Skies_f));
            Cmd_AddCommand(c"games".as_ptr(), Some(FS_Games_f));
            Cmd_AddCommand(c"game".as_ptr(), Some(Host_Game_f));
        }
    }

    // -basedir <path> overrides the system supplied base directory
    let i = parm(c"-basedir");
    // SAFETY: i comes from the current host argv, which survives startup.
    if let Some(base) = unsafe { fs_startup_arg(i) } {
        // SAFETY: The option supplies a live C string; host_parms is exclusive during setup.
        unsafe {
            FS_BASEDIR = base;
            if *base == 0 {
                Sys_Error(c"Bad argument to -basedir".as_ptr());
            }
            if !do_userdirs() {
                (*host_parms).userdir = base;
            }
        }
        if !client {
            // SAFETY: The function name and selected basedir are stable strings.
            unsafe {
                CON_Printf(
                    PRINT_TERMONLY,
                    c"%s: basedir changed to: %s\n".as_ptr(),
                    c"FS_Init".as_ptr(),
                    FS_BASEDIR,
                );
            }
        }
    } else {
        // SAFETY: The host supplies a persistent default basedir.
        unsafe { FS_BASEDIR = (*host_parms).basedir };
    }
    if client {
        // SAFETY: Each print reads a live host path; retain no borrow across callbacks.
        unsafe {
            CON_Printf(info, c"\nGame directory: %s\n".as_ptr(), FS_BASEDIR);
            CON_Printf(info, c"User directory: %s\n".as_ptr(), (*host_parms).userdir);
        }
    }

    // step 1: start up with data1 by default
    // SAFETY: The base path is ready and startup owns the empty search list.
    unsafe { fs_add_game_directory(c"data1".as_ptr(), 1) };

    // SAFETY: This thread owns the data1 flags. Publish the derived flags before errors.
    let flags = unsafe {
        gameflags = startup::installation_flags(gameflags);
        gameflags
    };
    if let Some(message) = startup::refusal(flags) {
        // SAFETY: All refusal strings are literal formats without arguments.
        unsafe { Sys_Error(message.as_ptr()) };
    }

    // finish the base filesystem setup
    if (flags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0 {
        // SAFETY: The registered cvar is installed; both calls take static strings.
        unsafe {
            Cvar_SetROM(c"registered".as_ptr(), c"1".as_ptr());
            CON_Printf(info, c"Game: Hexen II (registered)\n".as_ptr());
        }
    } else if (flags & GAME_OEM) != 0 {
        // SAFETY: The OEM cvar is installed; both calls take static strings.
        unsafe {
            Cvar_SetROM(c"oem".as_ptr(), c"1".as_ptr());
            CON_Printf(info, c"Game: Hexen II (OEM, Continent of Blackmarsh)\n".as_ptr());
        }
    } else if (flags & (GAME_DEMO | GAME_OLD_DEMO)) != 0 {
        // SAFETY: Static diagnostic takes no arguments.
        unsafe { CON_Printf(info, c"Game: Hexen II (demo)\n".as_ptr()) };
    // SAFETY: The command line and data1 mount are established.
    } else if unsafe { fs_test_data_opt_in() } {
        // SAFETY: The format takes no arguments.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"*** TEST DATA MODE: synthetic content, not Hexen II (-testdata) ***\n".as_ptr(),
            );
        }
    } else {
        // No proper Raven data.  The Windows and Unix forms differ only in how
        // they name the fetch helper; the browser form names the launcher's
        // import controls and demo button instead, matching the C's
        // __EMSCRIPTEN__ arm, and the text is the C's verbatim
        // (uhexen2-49ep, uhexen2-bmj9).
        // SAFETY: Each target supplies exactly the live basedir strings its format requests.
        unsafe {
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
    }

    // SAFETY: Read mount state afresh after the cvar and console callbacks.
    if (unsafe { gameflags } & (GAME_OLD_DEMO | GAME_REGISTERED_OLD | GAME_OLD_OEM)) != 0 {
        // SAFETY: Static diagnostic takes no arguments.
        unsafe {
            CON_Printf(
                PRINT_TERMONLY,
                c"Using old/unsupported, pre-1.11 version pak files.\n".as_ptr(),
            );
        }
    }
    // SAFETY: The base list is live and registration reads it on the engine thread.
    if unsafe { (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0 && CheckRegistered() != 0 } {
        // SAFETY: Static diagnostic takes no arguments.
        unsafe { Sys_Error(c"Unable to verify retail version data.".as_ptr()) };
    }
    let maps = parm(c"-quakemaps");
    let mode = startup::quake_mode(
        maps, has(c"-quakecross"), has(c"-quakeprogs"), has(c"-quakeplayer"),
    ).unwrap_or_else(|message| {
        // SAFETY: The mode refusals are static formats without substitutions.
        unsafe { Sys_Error(message.as_ptr()) }
    });
    if maps != 0 && !crate::HWSV {
        // SAFETY: maps indexes the live host argument table.
        let Some(path) = (unsafe { fs_startup_arg(maps) }) else {
            // SAFETY: Static diagnostic takes no arguments.
            unsafe { Sys_Error(c"-quakemaps requires a Quake PAK path".as_ptr()) };
        };
        // SAFETY: The path is a persistent argv string, and the base list is ready.
        let set = unsafe { fs_quake_load_paks(path, mode) };
        if set.count == 0 {
            // SAFETY: The path argument is a live argv string.
            unsafe { Sys_Error(c"No usable Quake maps in %s".as_ptr(), path) };
        }
        // The menu's refusal, for the command line's mode (#1191).
        // SAFETY: The nonempty set still owns the loaded pak0.
        if fs_quake_pak0_verdict(mode, |name| unsafe { fs_quake_pack_has(set.pak[0], name) })
            == FS_QUAKE_PROBE_RERELEASE
        {
            // SAFETY: The path argument is a live argv string.
            unsafe {
                Sys_Error(
                    c"%s is the 2021 rerelease's, which this mode does not run (#1191)"
                        .as_ptr(),
                    path,
                );
            }
        }
        // Remembered so a game switch out of a menu-picked Quake mode puts
        // the command line's archive and mode back (fs_quake_follow_game).
        // SAFETY: The persistent startup selection transfers all fresh packs to the base list.
        unsafe {
            FS_QUAKE_STARTUP_PAK = path;
            FS_QUAKE_STARTUP_MODE = mode;
            fs_quake_install(&set, mode, path);
        }
    }

    // Only hwsv permits modified content on demo data.
    // SAFETY: Re-read flags after the Quake mount, which may mark the game modified.
    let flags = unsafe { gameflags };
    if !crate::HWSV
        && (flags & GAME_MODIFIED) != 0
        && (flags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) == 0
    {
        // SAFETY: Static diagnostic takes no arguments.
        unsafe {
            Sys_Error(
                c"You must have the full version of Hexen II to play modified games".as_ptr(),
            );
        }
    }

    // Mark the end of step 1.  Everything at or below this point is the base
    // game and nothing else; Host_Game_f unwinds here to return to data1.
    // uhexen2-5vb6.
    // SAFETY: All mounts through the current head survive mission pack rollback.
    unsafe { FS_BASE_NOMP_SEARCHPATHS = FS_SEARCHPATHS };

    // step 2: portals directory (mission pack)
    let check_portals = startup::portals(flags, has, |flag| {
        // SAFETY: Each option index comes from the live argument table.
        unsafe { fs_startup_arg(parm(flag)) }.is_some()
    }).unwrap_or_else(|message| {
        // SAFETY: The mission pack refusal has no format arguments.
        unsafe { Sys_Error(message.as_ptr()) }
    });
    // SAFETY: The protocol is initialized on Hexen II; hwsv short-circuits the read.
    if check_portals && unsafe { old_protocol_requested() } {
        // SAFETY: Static diagnostic takes no arguments.
        unsafe { Sys_Error(c"Old protocol request not compatible with the Mission Pack".as_ptr()) };
    }

    if check_portals {
        // SAFETY: Startup owns the list. The mark stays live beneath the new nodes.
        let mark = unsafe { FS_SEARCHPATHS };
        // SAFETY: The reserved name is static and the base is already installed.
        unsafe { fs_add_game_directory(c"portals".as_ptr(), 1) };
        // SAFETY: The engine thread owns flags updated by the mount.
        if (unsafe { gameflags } & GAME_PORTALS) == 0 {
            // back out searchpaths from invalid mission pack installations,
            // because the portals directory is reserved for the mission pack
            // SAFETY: The literal diagnostic takes no arguments.
            unsafe {
                CON_Printf(
                    info,
                    c"WARNING: Missing or invalid mission pack installation. Using data1.\n".as_ptr(),
                );
            }

            // SAFETY: The mark is still reachable and the failed mount has no other users.
            unsafe { fs_unwind_searchpaths(mark, 1) };
            // back to data1 -- all three, the way Host_Game_f's own
            // reset-to-data1 does it, since leaving fs_gamedir_nopath on
            // "portals" while the path holds only data1 makes the engine
            // misreport which game it is running (uhexen2-1bmj).
            // SAFETY: Restore all three owned buffers at their declared capacities from static data1.
            unsafe {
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
        }
        // nothing to do on success: the portals entry stays where
        // FS_AddGameDirectory put it, below fs_base_searchpaths.
    }

    // step 3: hw directory (hexenworld)
    if crate::HWSV {
        // SAFETY: Startup owns the initialized list and the reserved name is static.
        unsafe { fs_add_game_directory(c"hw".as_ptr(), 1) };
        // SAFETY: Only the engine thread accesses mount flags.
        unsafe {
            if (gameflags & GAME_HEXENWORLD) == 0 {
                Sys_Error(c"You must have the HexenWorld data installed".as_ptr());
            }
        }
        // hw is added ABOVE portals, so one pointer cannot mark a base that
        // keeps hw and drops the mission pack; HexenWorld never rolls back to
        // data1 at runtime, so the two marks collapse.
        // SAFETY: No further HexenWorld rollback discards this permanent mount.
        unsafe { FS_BASE_NOMP_SEARCHPATHS = FS_SEARCHPATHS };
    }

    // this is the end of our base searchpath: any gamedirs set later, from
    // -game, exec'd configs or the server, are freed up to here.
    // SAFETY: Startup owns the list and this head is the final base mark.
    unsafe { FS_BASE_SEARCHPATHS = FS_SEARCHPATHS };

    let mut i = parm(c"-game");
    if i == 0 {
        i = parm(c"-mod");
    }
    // -quakeplayer plays in the mode's own gamedir, as the menu row's `game
    // quake-player` does, so New Game asks Quake's skill and saves stay apart
    // (#1174).  The other switches stay in data1: tools/crossover_trace
    // stages its maps and progs there.  -game/-mod still win, and the menu's
    // registered-only gate applies here too.
    // SAFETY: Startup owns the mount state and supplies the mode table's static name.
    unsafe {
        if i == 0
            && !crate::HWSV
            && FS_QUAKE_STARTUP_MODE == FS_QUAKE_PLAYER
            && (gameflags & (GAME_REGISTERED | GAME_REGISTERED_OLD)) != 0
        {
            FS_Gamedir(fs_quake_game_for_mode(FS_QUAKE_PLAYER).as_ptr());
        }
    }
    if i != 0 {
        // only registered versions can do -game/-mod
        // SAFETY: Read the current flags after all mounts.
        if (unsafe { gameflags } & (GAME_REGISTERED | GAME_REGISTERED_OLD)) == 0 {
            // SAFETY: Static diagnostic takes no arguments.
            unsafe {
                Sys_Error(
                    c"You must have the full version of Hexen II to play modified games".as_ptr(),
                );
            }
        }
        // add basedir/gamedir as an override game.  Portals sits below it
        // already (step 2 put it there), and it is deliberately not re-added
        // when step 2 rolled it back: that rollback means the mission pack
        // failed validation, and putting the directory back would serve a
        // broken install's files to the mod anyway (uhexen2-6h8x/ofgb).
        // SAFETY: The selected index comes from the live host argument table.
        if let Some(dir) = unsafe { fs_startup_arg(i) } {
            // SAFETY: The override is a persistent argv string above the saved base mark.
            unsafe { fs_startup_game(dir) };
        }
    }
    // SAFETY: The host has initialized its dedicated-mode state.
    if !unsafe { crate::zone::dedicated() } {
        // SAFETY: All startup mounts and rollbacks are complete.
        unsafe { fs_report_packs() };
    }
    if !crate::CLIENT {
        // SAFETY: The server console is ready by filesystem startup.
        unsafe { FS_PrintStartupNotice() };
    }
}

/// What FS_Init has to tell the player, held until there is a console to
/// tell it in (#1242).
static mut FS_STARTUP_NOTICE: [c_char; 512] = [0; 512];

/// `-game`/`-mod` at launch, held to what `game <dir>` holds a runtime switch
/// to (#1238): Quake's data is refused, and a game the client cannot draw
/// leaves the base game as FS_Init built it, rather than a Sys_Error in
/// Draw_Init (#1242).
///
/// # Safety
/// The engine thread must own the initialized filesystem and its live base mark. `dir` is a
/// persistent argv C string independent of the directory and notice buffers. Callbacks must not
/// change the search list during rollback.
unsafe fn fs_startup_game(dir: *const c_char) {
    let notice = (&raw mut FS_STARTUP_NOTICE).cast::<c_char>();
    // SAFETY: Both host roots and dir are readable; the static notice spans 512 characters.
    unsafe {
        if FS_IsQuakeData(fs_basedir_ptr(), dir) != 0
            || FS_IsQuakeData((*host_parms).userdir, dir) != 0
        {
            q_snprintf(
                notice,
                512,
                c"\"%s\" holds Quake's data, not a Hexen II mod: %s\n".as_ptr(),
                dir,
                quake_data_hint(),
            );
            return;
        }
    }

    let mut nopath = [0 as c_char; MAX_QPATH];
    let mut gamedir = [0 as c_char; MAX_OSPATH];
    let mut userdir = [0 as c_char; MAX_OSPATH];
    // SAFETY: The engine directory strings and corresponding local buffers have matching sizes.
    unsafe {
        q_strlcpy(nopath.as_mut_ptr(), (&raw const fs_gamedir_nopath).cast::<c_char>(), MAX_QPATH);
        q_strlcpy(gamedir.as_mut_ptr(), (&raw const FS_GAMEDIR).cast::<c_char>(), MAX_OSPATH);
        q_strlcpy(userdir.as_mut_ptr(), (&raw const FS_USERDIR).cast::<c_char>(), MAX_OSPATH);
    }

    // SAFETY: The base is mounted and dir stays valid across any callbacks.
    unsafe { FS_Gamedir(dir) };
    // SAFETY: Compare only the freshly read name and the terminated local snapshot.
    if unsafe { q_strcasecmp((&raw const fs_gamedir_nopath).cast::<c_char>(), nopath.as_ptr()) } == 0 {
        return; // nothing was mounted: the base game, or a reserved name
    }
    // SAFETY: Check assets against the newly mounted game on the engine thread.
    let why = unsafe { game_unusable() };
    if why.is_null() {
        return;
    }
    // SAFETY: The reason and both directory strings are valid while formatting into the notice.
    unsafe {
        q_snprintf(
            notice,
            512,
            c"Can't start in \"%s\": %s.  Staying in %s.\n".as_ptr(),
            dir,
            why,
            nopath.as_ptr(),
        );
    }
    // SAFETY: The base mark stays reachable; the snapshots are disjoint and match buffer capacities.
    unsafe {
        fs_unwind_searchpaths(FS_BASE_SEARCHPATHS, 0);
        q_strlcpy((&raw mut fs_gamedir_nopath).cast::<c_char>(), nopath.as_ptr(), MAX_QPATH);
        q_strlcpy((&raw mut FS_GAMEDIR).cast::<c_char>(), gamedir.as_ptr(), MAX_OSPATH);
        q_strlcpy((&raw mut FS_USERDIR).cast::<c_char>(), userdir.as_ptr(), MAX_OSPATH);
    }
}

/// `FS_PrintStartupNotice` -- print, once, what FS_Init refused at launch.
/// The servers print it from FS_Init; the client calls this after Con_Init,
/// so the player sees it in the console too (#1242).
///
/// # Safety
/// Call on the engine thread with a live console. Do not reenter notice printing or overwrite
/// the notice from the print callback.
#[no_mangle]
pub unsafe extern "C" fn FS_PrintStartupNotice() {
    let notice = (&raw mut FS_STARTUP_NOTICE).cast::<c_char>();
    // SAFETY: The fixed engine notice buffer is initialized and serialized.
    if unsafe { *notice } != 0 {
        // SAFETY: The formatted notice is terminated; clear it only after the callback returns.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), notice);
            *notice = 0;
        }
    }
}

//============================================================================
// the loader group
//============================================================================

/// `FS_FOpen` -- `Sys_fopen`: on Windows the path is UTF-8 and the CRT wants
/// UTF-16, which the `fopen` extern above resolves to (quakefs.c:38).
///
/// # Safety
/// Both strings must be readable through their NUL and `mode` a valid fopen mode.
unsafe fn fs_fopen(path: *const c_char, mode: *const c_char) -> *mut LibcFile {
    // SAFETY: the caller supplies the two CRT strings.
    unsafe { fopen(path, mode) }
}

/// `FS_CompareZipNames` -- the `qsort` comparator the pk3 scan sorts names
/// with.  Reproduced here with the hashinlines because it belongs to the
/// loader half of the file.
///
/// # Safety
/// Both qsort elements must start with a NUL-terminated archive name.
unsafe extern "C" fn fs_compare_zip_names(a: *const c_void, b: *const c_void) -> c_int {
    // SAFETY: each element is a character array, not a pointer to one.
    unsafe { q_strcasecmp(a.cast(), b.cast()) }
}

/// The `sys_printf!` sites, written out: `CON_Printf` with `_PRINT_TERMONLY`.
///
/// # Safety
/// `fmt` must take one `%s`; both strings must remain readable through the call.
#[inline]
unsafe fn sys_print1(fmt: *const c_char, a1: *const c_char) {
    // SAFETY: the caller guarantees the format and string lifetime.
    unsafe { CON_Printf(PRINT_TERMONLY, fmt, a1) };
}

/// Archive formats and mount policy. No engine storage or file handles here.
mod archive_core {
    #![forbid(unsafe_code)]

    use super::*;

    pub(super) fn check_known_paks(dir: &CStr, paknum: c_int, numfiles: c_int, crc: u16) -> c_uint {
        let Some(pak) = PAKDATA.get(paknum as usize) else {
            return GAME_MODIFIED;
        };
        if dir != pak.dirname {
            return GAME_MODIFIED;
        }
        if numfiles != pak.numfiles {
            let matches = |data: &PakDataC| numfiles == data.numfiles && crc == data.crc as u16;
            return match paknum {
                0 if numfiles == DEMO_PAKDATA[0].numfiles && crc == DEMO_PAKDATA[0].crc as u16 => GAME_DEMO,
                0 if matches(&OEM0_PAKDATA[0]) => GAME_OEM0,
                0 if matches(&OLD_PAKDATA[2]) => GAME_OLD_DEMO,
                0 if matches(&OLD_PAKDATA[0]) => GAME_OLD_CDROM0,
                0 if matches(&OLD_PAKDATA[3]) => GAME_OLD_OEM0,
                1 if matches(&OLD_PAKDATA[1]) => GAME_OLD_CDROM1,
                2 if matches(&OLD_PAKDATA[4]) => GAME_OLD_OEM2,
                4 if matches(&OLD_PAKDATA[5]) => GAME_HEXENWORLD,
                _ => GAME_MODIFIED,
            };
        }
        if crc != pak.crc as u16 {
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

    pub(super) fn check_known_zip(
        dir: &CStr,
        numfiles: c_int,
        mut lookup: impl FnMut(&CStr) -> Option<c_int>,
    ) -> (c_uint, bool) {
        let mut flags = 0;
        let mut taken = 0;
        let mut whole = false;
        'content: for cd in CONTENTDATA.iter() {
            if dir != cd.dirname {
                continue;
            }
            for mark in cd.marks {
                let Some(filelen) = lookup(mark.name) else {
                    continue 'content;
                };
                // Only the first matching name counts, even if its size is wrong.
                if filelen != mark.filelen {
                    continue 'content;
                }
            }
            flags |= cd.gameflag;
            taken |= cd.supersedes;
            if numfiles == cd.numfiles {
                whole = true;
            }
        }
        (flags & !taken, whole)
    }

    pub(super) fn report_offset(path: &CStr, base: &CStr) -> usize {
        let base = base.to_bytes();
        let Some(tail) = path.to_bytes().strip_prefix(base) else {
            return 0;
        };
        if base.is_empty() {
            return 0;
        }
        if tail.first().is_some_and(|&c| is_dir_separator(c as c_char)) {
            base.len() + 1
        } else if is_dir_separator(base[base.len() - 1] as c_char) {
            base.len()
        } else {
            0
        }
    }

    fn le_int(bytes: &[u8]) -> c_int {
        c_int::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]])
    }

    pub(super) const PACK_ENTRY_SIZE: usize = core::mem::size_of::<PackFileC>();

    /// A ragged directory can fit the rounded-down count but overrun the buffer.
    /// Check the byte length itself, and widen the sum even on 32-bit targets.
    pub(super) fn pack_directory(
        header: &[u8; core::mem::size_of::<PackHeaderC>()],
        paksize: c_long,
    ) -> Result<(c_long, usize), (c_int, c_int)> {
        let dirofs = le_int(&header[4..]);
        let dirlen = le_int(&header[8..]);
        if dirofs < 0
            || dirlen < 0
            || dirlen % PACK_ENTRY_SIZE as c_int != 0
            || dirlen > MAX_FILES_IN_PACK * PACK_ENTRY_SIZE as c_int
            || dirofs as i64 + dirlen as i64 > paksize as i64
        {
            return Err((dirlen, dirofs));
        }
        Ok((dirofs as c_long, dirlen as usize))
    }

    pub(super) fn pack_hash_size(count: usize) -> c_int {
        // Unlike ZIP, use the next strictly larger power of two, up to the cap.
        (count + 1).next_power_of_two().min(MAX_FILES_IN_PACK as usize) as c_int
    }

    fn pack_path<'a>(
        mut path: &'a [u8],
        private: &'a mut [u8; 6 + PAK_PATH_LENGTH],
        quake: c_int,
    ) -> Option<&'a [u8]> {
        if quake != FS_QUAKE_NONE {
            let native = quake == FS_QUAKE_PROGS || quake == FS_QUAKE_CROSS || quake == FS_QUAKE_PLAYER;
            // Keep Quake out of the normal palette and VM search. Never mount
            // startup scripts or configuration from a map archive.
            if path == b"gfx/palette.lmp" {
                path = b"gfx/quakepal.lmp";
            } else if native && path == b"progs.dat" {
                path = b"quake/progs.dat";
            } else if path == b"gfx.wad"
                || (path.starts_with(b"gfx/") && path.ends_with(b".lmp"))
                || (quake == FS_QUAKE_MAPS && FS_QUAKE_MAPS_MODELS.contains(&path))
            {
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
                    return None;
                }
            }
        }
        Some(path)
    }

    pub(super) enum PackEntry<'a> {
        Empty(c_int),
        Outside(&'a [u8]),
        File(&'a [u8], c_int, c_int),
    }

    pub(super) fn visit_pack(
        directory: &[u8],
        paksize: c_long,
        quake: c_int,
        mut visit: impl FnMut(PackEntry<'_>),
    ) {
        let mut private = [0u8; 6 + PAK_PATH_LENGTH];
        for (n, entry) in directory.chunks_exact(PACK_ENTRY_SIZE).enumerate() {
            // All 56 bytes may be used, without a NUL.
            let (name, fields) = entry.split_at(PAK_PATH_LENGTH);
            let name = &name[..name.iter().position(|&c| c == 0).unwrap_or(name.len())];
            if name.is_empty() {
                visit(PackEntry::Empty(n as c_int));
                continue;
            }
            let Some(path) = pack_path(name, &mut private, quake) else {
                continue;
            };
            let filepos = le_int(fields);
            let filelen = le_int(&fields[4..]);
            if filepos < 0 || filelen < 0 || filepos as i64 + filelen as i64 > paksize as i64 {
                visit(PackEntry::Outside(name));
            } else {
                visit(PackEntry::File(path, filepos, filelen));
            }
        }
    }

    pub(super) const ZIP_LOCALHDR_SIZE: usize = 30;

    pub(super) fn zip_offset(hdr: &[u8; ZIP_LOCALHDR_SIZE], localhdr: u64) -> c_int {
        if hdr[..4] != *b"PK\x03\x04" {
            return -1;
        }
        let namelen = u16::from_le_bytes([hdr[26], hdr[27]]);
        let extralen = u16::from_le_bytes([hdr[28], hdr[29]]);
        let skip = ZIP_LOCALHDR_SIZE as u64 + namelen as u64 + extralen as u64;
        // Offsets that don't fit filepos must use the inflation path.
        localhdr.checked_add(skip).and_then(|pos| c_int::try_from(pos).ok()).unwrap_or(-1)
    }

    pub(super) fn zip_directory(count: u32) -> Option<(core::ops::Range<u32>, c_int)> {
        if !(1..=MAX_FILES_IN_ZIP as u32).contains(&count) {
            return None;
        }
        Some((0..count, count.next_power_of_two().max(16) as c_int))
    }

    pub(super) enum ZipEntry {
        Directory,
        Refused(&'static CStr),
        InflateLimit(c_uint, c_uint),
        File { filelen: c_int, filepos: c_int },
    }

    pub(super) fn zip_entry(stat: &MzZipArchiveFileStat) -> ZipEntry {
        if stat.m_is_directory != 0 {
            return ZipEntry::Directory;
        }
        if stat.m_is_supported == 0 {
            return ZipEntry::Refused(c"WARNING: %s: unsupported entry %s, skipped\n");
        }
        if stat.m_uncomp_size > c_int::MAX as u64 {
            return ZipEntry::Refused(c"WARNING: %s: entry %s too large, skipped\n");
        }
        if stat.m_method != 0 && stat.m_uncomp_size > MAX_ZIP_INFLATE as u64 {
            let mb = ((stat.m_uncomp_size + (1 << 20) - 1) >> 20) as c_uint;
            return ZipEntry::InflateLimit(mb, (MAX_ZIP_INFLATE >> 20) as c_uint);
        }
        if !stat.m_filename[..MAX_QPATH].contains(&0) {
            return ZipEntry::Refused(c"WARNING: %s: entry name too long, skipped: %s\n");
        }
        ZipEntry::File {
            filelen: stat.m_uncomp_size as c_int,
            // STORED offsets are resolved on first open; -2 requires inflation.
            filepos: if stat.m_method == 0 { -1 } else { -2 },
        }
    }
}

/// # Safety
/// `file` must be a live, seekable stream exclusively used by this loader.
unsafe fn archive_size(file: *mut LibcFile) -> c_long {
    // SAFETY: the caller keeps the stream open through both CRT calls.
    if unsafe { fseek(file, 0, SEEK_END) } != 0 {
        return -1;
    }
    // SAFETY: the seek succeeded on the same live stream.
    unsafe { ftell(file) }
}

/// # Safety
/// `hash` must be an initialized, exclusively owned archive index with room
/// for `index`; `name` must be a terminated entry name.
unsafe fn index_archive_file(hash: *mut HashIndexC, name: *const c_char, index: c_int) {
    // SAFETY: both the name and hash are live until insertion finishes.
    let key = unsafe { hash_generate_key_string(hash, name, 0) };
    // SAFETY: the loader sized the table for every directory entry.
    unsafe { Hash_Add(hash, key, index) };
}

/// # Safety
/// `hash` must be the completed hash for the initialized `files` prefix and
/// remain unchanged during the lookups.
unsafe fn check_known_zip(
    dir: &CStr,
    hash: *mut HashIndexC,
    files: &[ZipFilesC],
) -> (c_uint, bool) {
    let numfiles = files.len() as c_int;
    archive_core::check_known_zip(dir, numfiles, |name| {
        // SAFETY: the bounded chain only accesses this prefix. Its names
        // were validated before insertion; lookup does not mutate the index.
        let i = unsafe { archive_index(hash, name.as_ptr(), numfiles, |i| files[i].name.as_ptr()) }?;
        Some(files[i].filelen)
    })
}

/// `FS_ZipRead` -- miniz's I/O callback, over the same FILE the rest of the
/// file layer uses so that UTF-8 archive paths keep working on Windows.
///
/// # Safety
/// `opaque` must be the live FILE installed by the loader. miniz supplies
/// a disjoint writable buffer of at least `n` bytes for this call.
unsafe extern "C" fn fs_zip_read(
    opaque: *mut c_void,
    ofs: u64,
    buf: *mut c_void,
    n: usize,
) -> usize {
    let f = opaque as *mut LibcFile;
    // SAFETY: miniz calls us while the archive owns this open stream.
    if ofs > c_long::MAX as u64 || unsafe { fseek(f, ofs as c_long, SEEK_SET) } != 0 {
        return 0;
    }
    // SAFETY: the callback contract supplies the full destination extent.
    unsafe { fread(buf, 1, n, f) }
}

/// `FS_ZipDataOffset` -- resolve where a STORED entry's bytes start, from the
/// local header rather than the central directory.
///
/// # Safety
/// `zip` must be live with exclusive access to its open stream.
unsafe fn fs_zip_data_offset(zip: *mut ZipPackC, localhdr: u64) -> c_int {
    let mut hdr = [0u8; archive_core::ZIP_LOCALHDR_SIZE];
    // SAFETY: the stream belongs to this ZIP, and hdr is a fresh local buffer.
    let got = unsafe { fs_zip_read((*zip).handle, localhdr, hdr.as_mut_ptr().cast(), hdr.len()) };
    if got != hdr.len() {
        return -1;
    }
    archive_core::zip_offset(&hdr, localhdr)
}

/// # Safety
/// Called on the engine thread while the host's dedicated state is live.
unsafe fn fs_detail_flags() -> c_uint {
    // SAFETY: the caller holds the engine-thread state.
    if unsafe { crate::zone::dedicated() } { PRINT_TERMONLY } else { 4 | 8 | PRINT_DEVEL }
}

/// Individual packs belong in developer output and the `path` command.
///
/// # Safety
/// On the engine thread, `path` and the configured base directory (if any)
/// must be readable C strings. The path must survive the diagnostic.
unsafe fn fs_report_pack(mut path: *const c_char, files: c_int, zip: bool) {
    // SAFETY: the loader runs on the engine thread.
    let flags = unsafe { fs_detail_flags() };
    if flags == PRINT_TERMONLY {
        // SAFETY: both strings are terminated and the count is a C int.
        unsafe {
            CON_Printf(
                flags,
                c"Added %s %s (%i files)\n".as_ptr(),
                if zip { c"archive" } else { c"packfile" }.as_ptr(),
                path,
                files,
            );
        }
        return;
    }
    // SAFETY: the configured root is read only on the engine thread.
    let base = unsafe { FS_BASEDIR };
    if !base.is_null() {
        // SAFETY: both strings live through this calculation, before printing.
        let skip = unsafe { archive_core::report_offset(CStr::from_ptr(path), CStr::from_ptr(base)) };
        path = path.wrapping_add(skip);
    }
    // SAFETY: the offset is within the terminated path, and the format
    // consumes two C strings and one C int in the indicated order.
    unsafe {
        CON_Printf(
            flags,
            c"Pack: %s (%i file%s)\n".as_ptr(),
            path,
            files,
            if files == 1 { c"" } else { c"s" }.as_ptr(),
        );
    }
}

/// `FS_LoadPackFile` -- load a pak's header and directory into a new
/// `pack_t`.
///
/// # Safety
/// Run on the engine thread with the zone and filesystem initialized.
/// `packfile` must remain a readable C string across diagnostics. The caller
/// takes ownership of a non-null result and must ultimately free the pack.
unsafe fn fs_load_pack_file(
    packfile: *const c_char,
    paknum: c_int,
    base_fs: c_int,
    quake: c_int,
    preview: Option<&mut c_uint>,
) -> *mut PackC {
    use archive_core::{PackEntry, PACK_ENTRY_SIZE};

    // SAFETY: the caller supplies a live path, and the mode is static.
    let packhandle = unsafe { fs_fopen(packfile, c"rb".as_ptr()) };
    if packhandle.is_null() {
        return core::ptr::null_mut();
    }

    let mut header = [0u8; core::mem::size_of::<PackHeaderC>()];
    // SAFETY: the stream is private to the loader until publication.
    let paksize = unsafe { archive_size(packhandle) };
    // SAFETY: the seek and bounded read use the same open stream and a local array.
    if paksize <= 0
        || unsafe { fseek(packhandle, 0, SEEK_SET) } != 0
        || unsafe { fread(header.as_mut_ptr().cast(), 1, header.len(), packhandle) } != header.len()
        || header[..4] != *b"PACK"
    {
        // SAFETY: the diagnostic uses the caller's path; we still own the stream.
        unsafe {
            sys_print1(c"WARNING: %s is not a packfile, ignored\n".as_ptr(), packfile);
            fclose(packhandle);
        }
        return core::ptr::null_mut();
    }

    let (dirofs, dirlen) = match archive_core::pack_directory(&header, paksize) {
        Ok(dir) => dir,
        Err((len, ofs)) => {
            // SAFETY: the path and two C ints match the format. Nothing else owns this FILE.
            unsafe {
                CON_Printf(
                    PRINT_TERMONLY,
                    c"WARNING: %s has a bad directory (dirlen: %i, dirofs: %i), ignored\n".as_ptr(),
                    packfile,
                    len,
                    ofs,
                );
                fclose(packhandle);
            }
            return core::ptr::null_mut();
        }
    };
    let count = dirlen / PACK_ENTRY_SIZE;
    if count == 0 {
        // SAFETY: the caller's path is live; release this unmounted stream.
        unsafe {
            sys_print1(c"WARNING: %s has no files, ignored\n".as_ptr(), packfile);
            fclose(packhandle);
        }
        return core::ptr::null_mut();
    }

    // malloc, not Z_Malloc: a full directory alone takes 7% of the client's zone.
    // SAFETY: count is bounded by MAX_FILES_IN_PACK, including on ILP32.
    let newfiles = unsafe { malloc(count * core::mem::size_of::<PakFilesC>()) }.cast::<PakFilesC>();
    if newfiles.is_null() {
        // SAFETY: the literal and bounded C int match the fatal diagnostic.
        unsafe {
            Sys_Error(
                c"%s: out of memory for %i pak entries".as_ptr(),
                c"FS_LoadPackFile".as_ptr(),
                count as c_int,
            );
        }
    }

    let mut info = [0u8; MAX_FILES_IN_PACK as usize * PACK_ENTRY_SIZE];
    let directory = &mut info[..dirlen];
    // SAFETY: the stream is live and the exact byte extent was checked before slicing.
    if unsafe { fseek(packhandle, dirofs, SEEK_SET) } != 0
        || unsafe { fread(directory.as_mut_ptr().cast(), 1, directory.len(), packhandle) } != dirlen
    {
        // SAFETY: both allocations remain unpublished and owned by this loader.
        unsafe {
            sys_print1(c"WARNING: %s: short read on directory, ignored\n".as_ptr(), packfile);
            free(newfiles.cast());
            fclose(packhandle);
        }
        return core::ptr::null_mut();
    }

    // CRC the original directory bytes, including entries later filtered out.
    let mut crc: u16 = 0;
    // SAFETY: the CRC functions only update the private accumulator.
    unsafe { CRC_Init(&mut crc) };
    for &byte in directory.iter() {
        // SAFETY: no pointer to the accumulator escapes the CRC call.
        unsafe { CRC_ProcessByte(&mut crc, byte) };
    }

    // SAFETY: Z_Malloc returns aligned, zeroed storage or fails fatally.
    let pack = unsafe { Z_Malloc(core::mem::size_of::<PackC>() as c_int, Z_MAINZONE) }.cast::<PackC>();
    // SAFETY: the new hash is uninitialized (zeroed) and private.
    let hash = unsafe { &raw mut (*pack).hash };
    // SAFETY: the table is a power of two covering all possible output indices.
    unsafe { Hash_Allocate(hash, archive_core::pack_hash_size(count)) };
    // SAFETY: malloc returned space for exactly count records. Only the prefix
    // written below is initialized; no reference to an unwritten record is formed.
    let slots = unsafe {
        core::slice::from_raw_parts_mut(newfiles.cast::<core::mem::MaybeUninit<PakFilesC>>(), count)
    };
    let mut numfiles: c_int = 0;
    archive_core::visit_pack(directory, paksize, quake, |entry| match entry {
        PackEntry::Empty(n) => {
            // SAFETY: the path and C int match this diagnostic.
            unsafe {
                CON_Printf(
                    PRINT_TERMONLY,
                    c"WARNING: %s: entry %i has no name, skipped\n".as_ptr(),
                    packfile,
                    n,
                );
            }
        }
        PackEntry::Outside(name) => {
            // SAFETY: the precision limits %s to this possibly unterminated field.
            unsafe {
                CON_Printf(
                    PRINT_TERMONLY,
                    c"WARNING: %s: entry %.*s lies outside the packfile, skipped\n".as_ptr(),
                    packfile,
                    name.len() as c_int,
                    name.as_ptr().cast::<c_char>(),
                );
            }
        }
        PackEntry::File(path, filepos, filelen) => {
            let dst = slots[numfiles as usize].write(PakFilesC { name: [0; MAX_QPATH], filepos, filelen });
            // Even the private "quake/" prefix leaves room for a trailing NUL.
            for (out, &byte) in dst.name[..path.len()].iter_mut().zip(path) {
                *out = byte as c_char;
            }
            // SAFETY: one insertion per accepted entry, into a table covering count slots.
            unsafe { index_archive_file(hash, dst.name.as_ptr(), numfiles) };
            numfiles += 1;
        }
    });

    if numfiles == 0 {
        // SAFETY: no resources have been published. Release each through its own allocator.
        unsafe {
            sys_print1(c"WARNING: %s has no usable files, ignored\n".as_ptr(), packfile);
            Hash_Free(hash);
            Z_Free(pack.cast());
            free(newfiles.cast());
            fclose(packhandle);
        }
        return core::ptr::null_mut();
    }

    // SAFETY: the pack is private, its filename holds MAX_OSPATH characters,
    // and only the initialized file prefix is exposed to lookups.
    unsafe {
        qerr_strlcpy(
            c"FS_LoadPackFile".as_ptr(),
            611,
            (&raw mut (*pack).filename).cast(),
            packfile,
            MAX_OSPATH,
        );
        (*pack).handle = packhandle;
        (*pack).numfiles = numfiles;
        (*pack).files = newfiles;
    }

    if let Some(flags) = preview {
        *flags |= archive_core::check_known_paks(c"portals", paknum, count as c_int, crc);
    } else {
        let flags = if base_fs != 0 {
            // SAFETY: the current game name is terminated, stable until the next engine call.
            let dir = unsafe { CStr::from_ptr((&raw const fs_gamedir_nopath).cast()) };
            archive_core::check_known_paks(dir, paknum, count as c_int, crc)
        } else {
            GAME_MODIFIED
        };
        // SAFETY: only this thread updates the flags, and the path is live through reporting.
        unsafe {
            gameflags |= flags;
            fs_report_pack(packfile, numfiles, false);
        }
    }
    pack
}

/// `FS_LoadZipFile` -- mount a .pk3/.zip as a searchpath entry.  Returns NULL
/// on anything malformed: these are optional content, so a bad archive costs a
/// warning rather than a Sys_Error.
///
/// # Safety
/// Run on the engine thread with the zone and filesystem initialized.
/// `zipfile` must remain a readable C string across diagnostics. The caller
/// owns a non-null result and must eventually release it with `fs_free_zip`.
unsafe fn fs_load_zip_file(zipfile: *const c_char, base_fs: c_int, preview: Option<&mut c_uint>) -> *mut ZipPackC {
    use archive_core::ZipEntry;

    // SAFETY: the caller supplies a live path, and the mode is static.
    let handle = unsafe { fs_fopen(zipfile, c"rb".as_ptr()) };
    if handle.is_null() {
        return core::ptr::null_mut();
    }
    // SAFETY: this loader owns the stream until the ZIP is published.
    let filesize = unsafe { archive_size(handle) };
    if filesize <= 0 {
        // SAFETY: no reader has been created; we still own the stream.
        unsafe { fclose(handle) };
        return core::ptr::null_mut();
    }

    // SAFETY: the engine zone supplies aligned, writable storage or aborts.
    let zip = unsafe { Z_Malloc(core::mem::size_of::<ZipPackC>() as c_int, Z_MAINZONE) }.cast::<ZipPackC>();
    // SAFETY: this private allocation has the exact embedded miniz layout.
    // Its stream stays open until after the reader is ended.
    let archive = unsafe {
        memset(zip.cast(), 0, core::mem::size_of::<ZipPackC>());
        (*zip).handle = handle;
        (*zip).archive.m_pRead = Some(fs_zip_read);
        (*zip).archive.m_pIO_opaque = handle;
        &raw mut (*zip).archive
    };
    // SAFETY: the callback and opaque stream are installed in the zeroed reader.
    if unsafe { mz_zip_reader_init(archive, filesize as u64, 0) } == 0 {
        // SAFETY: failed initialization leaves no reader to end.
        unsafe {
            sys_print1(c"WARNING: %s is not a valid zip archive, ignored\n".as_ptr(), zipfile);
            Z_Free(zip.cast());
            fclose(handle);
        }
        return core::ptr::null_mut();
    }

    // SAFETY: successful initialization set the public count field.
    let numentries = unsafe { (*archive).m_total_files };
    let Some((entries, hashsize)) = archive_core::zip_directory(numentries) else {
        if numentries == 0 {
            // SAFETY: the caller's path remains live.
            unsafe { sys_print1(c"WARNING: %s has no files, ignored\n".as_ptr(), zipfile) };
        } else {
            // SAFETY: the path, unsigned count and signed limit match the format.
            unsafe {
                CON_Printf(
                    PRINT_TERMONLY,
                    c"WARNING: %s has %u files (max. allowed is %i), ignored\n".as_ptr(),
                    zipfile,
                    numentries,
                    MAX_FILES_IN_ZIP,
                );
            }
        }
        // SAFETY: end the private reader before freeing its backing storage and stream.
        unsafe {
            mz_zip_reader_end(archive);
            Z_Free(zip.cast());
            fclose(handle);
        }
        return core::ptr::null_mut();
    };

    // malloc, not Z_Malloc: MAX_FILES_IN_ZIP entries exceed the 2 MB zone.
    let count = entries.len();
    // SAFETY: the count was capped before multiplying, including on ILP32.
    let newfiles = unsafe { malloc(count * core::mem::size_of::<ZipFilesC>()) }.cast::<ZipFilesC>();
    if newfiles.is_null() {
        // SAFETY: the literal and unsigned entry count match the fatal diagnostic.
        unsafe {
            Sys_Error(
                c"%s: out of memory for %u zip entries".as_ptr(),
                c"FS_LoadZipFile".as_ptr(),
                numentries,
            );
        }
    }

    // SAFETY: the archive owns a zeroed hash, sized for the bounded entry count.
    let hash = unsafe { &raw mut (*zip).hash };
    // SAFETY: hashsize is a power of two covering all possible output indices.
    unsafe { Hash_Allocate(hash, hashsize) };
    // SAFETY: malloc returned count uninitialized slots, private until publication.
    let slots = unsafe {
        core::slice::from_raw_parts_mut(newfiles.cast::<core::mem::MaybeUninit<ZipFilesC>>(), count)
    };
    let mut numfiles: c_int = 0;
    for i in entries {
        // SAFETY: the C stat contains only integer fields and byte arrays.
        let mut stat: MzZipArchiveFileStat = unsafe { core::mem::zeroed() };
        // SAFETY: i is in the reader's advertised range and stat is the complete C layout.
        if unsafe { mz_zip_reader_file_stat(archive, i, &mut stat) } == 0 {
            continue;
        }
        match archive_core::zip_entry(&stat) {
            ZipEntry::Directory => continue,
            ZipEntry::Refused(fmt) => {
                // SAFETY: miniz terminates m_filename; these formats take exactly two strings.
                unsafe { CON_Printf(PRINT_TERMONLY, fmt.as_ptr(), zipfile, stat.m_filename.as_ptr()) };
            }
            ZipEntry::InflateLimit(mb, limit) => {
                // SAFETY: both paths are terminated and both sizes are unsigned C ints.
                unsafe {
                    CON_Printf(
                        PRINT_TERMONLY,
                        c"WARNING: %s: deflated entry %s inflates to %u MB, over the %u MB limit -- skipped\n"
                            .as_ptr(),
                        zipfile,
                        stat.m_filename.as_ptr(),
                        mb,
                        limit,
                    );
                }
            }
            ZipEntry::File { filelen, filepos } => {
                let entry = slots[numfiles as usize].write(ZipFilesC {
                    name: stat.m_filename[..MAX_QPATH].try_into().unwrap(),
                    index: i,
                    filelen,
                    filepos,
                });
                // SAFETY: the accepted name contains a NUL, and one insertion
                // per entry fits the table sized to the full directory.
                unsafe { index_archive_file(hash, entry.name.as_ptr(), numfiles) };
                numfiles += 1;
            }
        }
    }

    if numfiles == 0 {
        // SAFETY: these resources are still private. End the reader before
        // releasing the enclosing object and its callback's FILE.
        unsafe {
            sys_print1(c"WARNING: %s has no usable files, ignored\n".as_ptr(), zipfile);
            Hash_Free(hash);
            free(newfiles.cast());
            mz_zip_reader_end(archive);
            Z_Free(zip.cast());
            fclose(handle);
        }
        return core::ptr::null_mut();
    }

    // SAFETY: the ZIP has MAX_OSPATH bytes for its name; only the fully
    // initialized prefix of the allocated table is exposed to consumers.
    unsafe {
        q_strlcpy((&raw mut (*zip).filename).cast(), zipfile, MAX_OSPATH);
        (*zip).numfiles = numfiles;
        (*zip).files = newfiles;
    }

    // A whole Raven repack must match both the marks and the file count.
    let (flags, whole) = if preview.is_some() || base_fs != 0 {
        let dir = if preview.is_some() {
            c"portals"
        } else {
            // SAFETY: the game name is terminated and lookup does not mutate engine state.
            unsafe { CStr::from_ptr((&raw const fs_gamedir_nopath).cast()) }
        };
        // SAFETY: each accepted stat wrote one complete slot and inserted
        // that same index. Neither table changes during recognition.
        let files = unsafe { core::slice::from_raw_parts(newfiles, numfiles as usize) };
        // SAFETY: hash and files describe the same still-private archive.
        unsafe { check_known_zip(dir, hash, files) }
    } else {
        (0, false)
    };
    if let Some(preview) = preview {
        *preview |= flags;
    } else {
        // SAFETY: the engine thread owns gameflags and the path survives reporting.
        unsafe {
            gameflags |= flags | if whole { 0 } else { GAME_MODIFIED };
            fs_report_pack(zipfile, numfiles, true);
        }
    }
    zip
}

/// `FS_ZipReadEntry` -- inflate a DEFLATED entry into a caller buffer.
///
/// # Safety
/// `entry` must be a validated member of the live reader `zip`. The caller
/// must own exclusive reader access and `entry->filelen` disjoint writable bytes.
unsafe fn fs_zip_read_entry(zip: *mut ZipPackC, entry: *const ZipFilesC, buf: *mut c_void) -> c_int {
    // SAFETY: this is an initialized directory entry, with nonnegative length.
    let (len, index) = unsafe { ((*entry).filelen, (*entry).index) };
    if len == 0 {
        return 1;
    }
    // SAFETY: the reader is live, the index belongs to it and the caller
    // supplies the full destination. No borrow crosses the miniz callback.
    let ok = unsafe {
        mz_zip_reader_extract_to_mem(&raw mut (*zip).archive, index, buf, len as usize, 0)
    };
    (ok != 0) as c_int
}

/// `FS_UnwindSearchpaths` -- pop and free every searchpath entry above
/// `mark`, leaving `fs_searchpaths` at `mark`.  Centralised because of
/// `fs_portals_path_id`: an id that outlives the entries it names would hand
/// PR_ShouldSubstituteProgs a stale answer (uhexen2-5vb6).
///
/// # Safety
/// On the engine thread, `mark` must remain reachable from the search head
/// (or be null). The prefix above it is exclusively owned by the filesystem,
/// with no outstanding users of the entries or their archive storage.
unsafe fn fs_unwind_searchpaths(mark: *mut SearchPathC, verbose: c_int) {
    // SAFETY: invalidate cached lookups before releasing any searchpath.
    unsafe { FS_LookupBatchInvalidate() };
    loop {
        // SAFETY: the engine thread owns the list. Reload its head after each pop.
        let head = unsafe { FS_SEARCHPATHS };
        if head == mark {
            break;
        }
        let head = if verbose != 0 {
            // SAFETY: reachability of mark implies this is a live node.
            let (pack, zip) = unsafe { ((*head).pack, (*head).zip) };
            // SAFETY: the selected owner contains a NUL-terminated name.
            // Keep only raw addresses across the console call.
            let (fmt, name) = if !pack.is_null() {
                (c"Removed packfile %s\n", unsafe { (&raw const (*pack).filename).cast::<c_char>() })
            } else if !zip.is_null() {
                (c"Removed archive %s\n", unsafe { (&raw const (*zip).filename).cast::<c_char>() })
            } else {
                (c"Removed path %s\n", unsafe { (&raw const (*head).filename).cast::<c_char>() })
            };
            // SAFETY: each format takes the one live string selected above.
            unsafe { CON_Printf(fs_detail_flags(), fmt.as_ptr(), name) };
            // SAFETY: the console may have reentered the filesystem. Reload
            // the head and its contents even if the zone reused the address.
            let current = unsafe { FS_SEARCHPATHS };
            if current != head {
                continue;
            }
            current
        } else {
            head
        };
        // SAFETY: this is the current head, strictly above the reachable mark.
        let (pack, zip) = unsafe { ((*head).pack, (*head).zip) };
        if !pack.is_null() {
            // SAFETY: this node uniquely owns its mounted pack.
            unsafe { fs_free_pack(pack) };
        } else if !zip.is_null() {
            // SAFETY: this node uniquely owns its mounted ZIP.
            unsafe { fs_free_zip(zip) };
        }
        // SAFETY: the head itself remains allocated until Z_Free. Save its
        // successor and clear the stale path id before releasing the node.
        unsafe {
            if FS_PORTALS_PATH_ID != 0 && (*head).path_id == FS_PORTALS_PATH_ID {
                FS_PORTALS_PATH_ID = 0;
            }
            let next = (*head).next;
            Z_Free(head.cast());
            FS_SEARCHPATHS = next;
        }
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
