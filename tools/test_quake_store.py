#!/usr/bin/env python3
"""Mods > Quake finds Steam, GOG and Epic Quake installs on its own (#1186).

When quake_path is unset, engine/rust/src/quakestore.rs searches, in order:
Quake's id1 in the Hexen II folder, the original Quake from Steam and GOG,
then the 2021 rerelease from Steam (its rerelease folder), GOG (Quake
Enhanced) and the Epic Games Store.  The first candidate whose PAK0.PAK is
Quake's wins, of the flavour asked for when both an original and a rerelease
are found (Ironwail's ChooseQuakeFlavor, kept as quake_flavor); not asked
yet, the original, so an existing setup keeps the original it found (#1191).
The search is ported from Ironwail (d5979e289c78, Quake/steam.c,
sys_sdl_unix.c, sys_sdl_win.c, common.c).

This runs the real module, compiled with rustc beside a small std shim for the
engine calls it makes (Sys_FileType, Sys_FindFirstFile...).  Its roots -- the
home folder, the registry's Steam and GOG paths, ProgramData -- are
arguments, so nothing here reads the real home folder or any store:

  - a fake Steam library (libraryfolders.vdf, appmanifest_2310.acf,
    steamapps/common/Quake/Id1/PAK0.PAK) under each of Steam's four
    folders is found, and so are a fake GOG install and fake Epic records
    (LauncherInstalled.dat and a .item manifest);
  - the order Hexen II folder > Steam > GOG > Steam rerelease > GOG
    Enhanced > Epic, and the command-line narrowing, are pinned;
  - a candidate whose PAK0.PAK is not Quake's is skipped, and is reported
    only when nothing better exists;
  - with both flavours installed, in one store or across stores, each
    flavour takes its own pak0, falls back to the other when its own is
    missing, and the search reports that both were found;
  - the VDF parser is differential: Ironwail's own VDB_Parse, compiled from
    the verbatim engine/rust/quakestore/tests/original_steam.c, and the Rust
    one must report the same pairs for a corpus and 400 random inputs;
  - quakefs.rs, menu.c, quakefs.h and quakefs_store.c agree with the module
    (quake_path beats every store, the menu names the store, the C and Rust
    constants match, the store ids match Ironwail's steam.h).

Every check also runs against mutants of quakestore.rs, and each must be
caught.  Needs rustc and cc.
"""
import os
from pathlib import Path
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STORE = ROOT / "engine/rust/src/quakestore.rs"
QUAKEFS = ROOT / "engine/rust/src/quakefs.rs"
MENU = ROOT / "engine/hexen2/menu.c"
QUAKEFS_H = ROOT / "engine/h2shared/quakefs.h"
STORE_C = ROOT / "engine/rust/quakefs_store.c"
CMAKE = ROOT / "engine/CMakeLists.txt"
ORIG_C = ROOT / "engine/rust/quakestore/tests/original_steam.c"
ORIG_H = ROOT / "engine/rust/quakestore/tests/original_steam.h"

FROM = {"NONE": 0, "PATH": 1, "BASEDIR": 2, "STEAM": 3, "STEAM_RERELEASE": 4,
        "GOG": 5, "GOG_ENHANCED": 6, "EPIC": 7}
SEARCH_BASEDIR, SEARCH_STEAM, SEARCH_GOG, SEARCH_EPIC = 1, 2, 4, 8
SEARCH_ALL = 15
ASK, ORIGINAL, REMASTERED = 0, 1, 2          # quakestore FLAVOR_*
FOUND_ORIGINAL, FOUND_RERELEASE = 1, 2       # quakestore FOUND_*
BOTH = FOUND_ORIGINAL | FOUND_RERELEASE

QUAKE_PAK = ["maps/e1m1.bsp", "gfx/palette.lmp", "progs.dat", "progs/player.mdl"]
NOT_QUAKE = ["maps/demo1.bsp", "gfx/palette.lmp"]   # Hexen II's shape
RERELEASE = QUAKE_PAK + ["maps/e2m1.bsp"]   # the 2021 pak0 folds every episode in


def function(text, signature):
    tail = r"[^{]*\{" if "fn " in signature else r"[^{;]*\{"
    start = re.search(re.escape(signature) + tail, text).start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


# ---------------------------------------------------------------- the shim

RUST_MAIN = r"""
#![allow(dead_code, non_snake_case)]
#[path = "@STORE@"]
mod quakestore;

use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int, c_void};

#[no_mangle]
pub extern "C" fn Sys_FileType(p: *const c_char) -> c_int {
    let s = unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned();
    match std::fs::metadata(&s) {
        Ok(m) if m.is_dir() => 2,
        Ok(m) if m.is_file() => 1,
        _ => 0,
    }
}

#[repr(C)]
pub struct Find { priv_: *mut c_void, name: [c_char; 4096] }
struct Walk { names: Vec<String>, next: usize }

unsafe fn find_next(ctx: *mut Find) -> *const c_char {
    let w = &mut *((*ctx).priv_ as *mut Walk);
    if w.next >= w.names.len() { return std::ptr::null(); }
    let n = w.names[w.next].as_bytes();
    w.next += 1;
    for (i, b) in n.iter().enumerate() { (*ctx).name[i] = *b as c_char; }
    (*ctx).name[n.len()] = 0;
    (*ctx).name.as_ptr()
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindFirstFile(ctx: *mut Find, path: *const c_char, pattern: *const c_char) -> *const c_char {
    (*ctx).priv_ = std::ptr::null_mut();
    let dir = CStr::from_ptr(path).to_string_lossy().into_owned();
    let pat = CStr::from_ptr(pattern).to_string_lossy().into_owned();
    assert!(pat.starts_with('*'));
    let Ok(rd) = std::fs::read_dir(&dir) else { return std::ptr::null() };
    let mut names: Vec<String> = rd.filter_map(|e| e.ok())
        .filter(|e| e.file_type().map(|t| t.is_file()).unwrap_or(false))
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n.ends_with(&pat[1..])).collect();
    names.sort();
    (*ctx).priv_ = Box::into_raw(Box::new(Walk { names, next: 0 })) as *mut c_void;
    find_next(ctx)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindNextFile(ctx: *mut Find) -> *const c_char {
    if (*ctx).priv_.is_null() { return std::ptr::null(); }
    find_next(ctx)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindClose(ctx: *mut Find) {
    if !(*ctx).priv_.is_null() { drop(Box::from_raw((*ctx).priv_ as *mut Walk)); }
    (*ctx).priv_ = std::ptr::null_mut();
}

#[no_mangle]
pub extern "C" fn QuakeFS_StoreRoot(_w: c_int, out: *mut c_char, _n: usize) -> c_int {
    unsafe { *out = 0; }
    0
}

fn esc(b: &[u8]) -> String {
    b.iter().map(|&c| if (0x21..0x7f).contains(&c) && c != b'\\' && c != b'|' {
        (c as char).to_string() } else { format!("\\x{:02x}", c) }).collect()
}

fn root(arg: &str, out: &mut quakestore::Path) {
    if arg != "-" { quakestore::join(out, &[arg.as_bytes()]); }
}

fn main() {
    let a: Vec<String> = std::env::args().collect();
    match a[1].as_str() {
        "vdb" => {
            let mut buf = std::fs::read(&a[2]).unwrap();
            buf.push(0);
            let ok = quakestore::vdb_parse(&mut buf, &mut |b: &[u8], path: &[quakestore::Span], k: quakestore::Span, v: quakestore::Span| {
                let p: Vec<String> = path.iter().map(|s| esc(&b[s.0..s.1])).collect();
                println!("{}|{}|{}|{}", path.len(), p.join("/"), esc(&b[k.0..k.1]), esc(&b[v.0..v.1]));
            });
            println!("RESULT {}", ok as i32);
        }
        "locate" => {
            let mut roots = quakestore::Roots::empty();
            root(&a[3], &mut roots.home);
            root(&a[4], &mut roots.steam);
            root(&a[5], &mut roots.gog);
            root(&a[6], &mut roots.gog_enhanced);
            root(&a[7], &mut roots.programdata);
            let search: u32 = a[8].parse().unwrap();
            let flavor: c_int = a[9].parse().unwrap();
            let base = CString::new(a[2].clone()).unwrap();
            let basep = if a[2] == "-" { std::ptr::null() } else { base.as_ptr() };
            let mut out = [0 as c_char; quakestore::PATH_MAX];
            // not 0, so a pick that never clears it shows
            let mut found: u32 = 0xf0;
            let from = unsafe { quakestore::locate(basep, &roots, search, flavor, &mut out, &mut found) };
            println!("{} {} {}", from, found, String::from_utf8_lossy(quakestore::path_bytes(&out)));
        }
        "pak" => {
            let p = CString::new(a[2].clone()).unwrap();
            println!("{}", unsafe { quakestore::pak_quake(p.as_ptr()) });
        }
        _ => panic!("unknown command"),
    }
}
"""

C_PRELUDE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define countof(x) (sizeof(x) / sizeof((x)[0]))
static int q_isspace (int c)
{
	switch (c) {
	case ' ': case '\t': case '\n': case '\r': case '\f': case '\v': return 1;
	}
	return 0;
}
"""

C_MAIN = r"""
static void esc (const char *s)
{
	for (; *s; s++)
	{
		unsigned char c = (unsigned char) *s;
		if (c > 0x20 && c < 0x7f && c != '\\' && c != '|')
			putchar (c);
		else
			printf ("\\x%02x", c);
	}
}
static void on_pair (vdbcontext_t *ctx, const char *key, const char *value)
{
	int i;
	printf ("%d|", ctx->depth);
	for (i = 0; i < ctx->depth; i++)
	{
		if (i)
			putchar ('/');
		esc (ctx->path[i]);
	}
	putchar ('|'); esc (key); putchar ('|'); esc (value); putchar ('\n');
}
int main (int argc, char **argv)
{
	FILE *f = fopen (argv[1], "rb");
	long n;
	char *buf;
	fseek (f, 0, SEEK_END); n = ftell (f); fseek (f, 0, SEEK_SET);
	buf = malloc (n + 1);
	if (fread (buf, 1, n, f) != (size_t) n) return 2;
	buf[n] = 0;
	fclose (f);
	printf ("RESULT %d\n", VDB_Parse (buf, on_pair, NULL) ? 1 : 0);
	return 0;
}
"""


def build_rust(store_text, td, tag):
    src_store = Path(td) / ("quakestore_%s.rs" % tag)
    src_store.write_text(store_text)
    main = Path(td) / ("main_%s.rs" % tag)
    main.write_text(RUST_MAIN.replace("@STORE@", str(src_store)))
    exe = Path(td) / ("store_%s" % tag)
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(main)],
                       capture_output=True, text=True)
    if r.returncode:
        return None, "rustc failed:\n" + r.stdout + r.stderr
    return exe, None


def build_c(td):
    orig = ORIG_C.read_text()
    start = orig.index("typedef struct vdbcontext_s vdbcontext_t;")
    end_fn = function(orig, "static qboolean VDB_Parse (char *buf, vdbcallback_t callback, void *userdata)")
    end = orig.index(end_fn) + len(end_fn)
    src = Path(td) / "vdb.c"
    src.write_text(C_PRELUDE + orig[start:end] + C_MAIN)
    exe = Path(td) / "vdb_c"
    r = subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-O1", "-Wall", "-Wno-unused-function",
                        "-o", str(exe), str(src)], capture_output=True, text=True)
    if r.returncode:
        sys.exit("FAIL: Ironwail's VDB_Parse did not compile:\n" + r.stdout + r.stderr)
    return exe


# ------------------------------------------------------------- the fixtures

def make_pak(path, names):
    path.parent.mkdir(parents=True, exist_ok=True)
    data = b"".join(b"DATA" for _ in names)
    dirofs = 12 + len(data)
    entries = b""
    for i, n in enumerate(names):
        entries += n.encode().ljust(56, b"\0") + struct.pack("<ii", 12 + 4 * i, 4)
    path.write_bytes(b"PACK" + struct.pack("<ii", dirofs, len(entries)) + data + entries)


def vdf_escape(s):
    return s.replace("\\", "\\\\").replace('"', '\\"')


def make_steam(steam_dir, library, quake_files=True, rerelease=None, appid="2310",
               installdir="Quake", orig=QUAKE_PAK, id1="Id1", other_lib=None):
    """A Steam install at steam_dir whose library `library` holds Quake."""
    (steam_dir / "config").mkdir(parents=True, exist_ok=True)
    libs = []
    # other_lib: a library without Quake before Quake's, and one after it
    # that names 2310 outside "apps", which must not count.
    if other_lib:
        libs.append((other_lib / "A", '"apps"\n\t\t{\n\t\t\t"220"\t\t"123"\n\t\t}\n'))
    libs.append((library, '"apps"\n\t\t{\n\t\t\t"228980"\t\t"1"\n\t\t\t"%s"\t\t"18689235"\n\t\t}\n' % appid))
    if other_lib:
        libs.append((other_lib / "B", '"contents"\n\t\t{\n\t\t\t"2310"\t\t"1"\n\t\t}\n'))
    body = "".join('\t"%d"\n\t{\n\t\t"path"\t\t"%s"\n\t\t"label"\t\t""\n\t\t%s\t}\n'
                   % (i, vdf_escape(str(lib)), apps) for i, (lib, apps) in enumerate(libs))
    (steam_dir / "config/libraryfolders.vdf").write_text('"libraryfolders"\n{\n' + body + "}\n")
    (library / "steamapps").mkdir(parents=True, exist_ok=True)
    acf = '"AppState"\n{\n\t"appid"\t\t"2310"\n\t"name"\t\t"Quake"\n'
    if installdir is not None:
        acf += '\t"installdir"\t\t"%s"\n' % installdir
    acf += '\t"UserConfig"\n\t{\n\t\t"installdir"\t\t"wrong"\n\t}\n}\n'
    (library / "steamapps/appmanifest_2310.acf").write_text(acf)
    game = library / "steamapps/common" / (installdir or "Quake")
    if quake_files:
        make_pak(game / id1 / "PAK0.PAK", orig)
    if rerelease:
        make_pak(game / "rerelease/id1/pak0.pak", rerelease)
    return game


def egs_launcher(programdata, location, ids=None):
    ns, item, app = ids or ("f57987ad149c43b3a7a66a7f10828f92", "19e3c0be6d6c4d4b84b1bc2248f94b43",
                            "18161d3ef68e4166968036626d173f25")
    p = programdata / "Epic/UnrealEngineLauncher/LauncherInstalled.dat"
    p.parent.mkdir(parents=True, exist_ok=True)
    loc = str(location).replace("\\", "\\\\").replace("/", "\\/")
    p.write_text('{\n\t"InstallationList": [\n\t\t{\n\t\t\t"InstallLocation": "C:\\\\Other",\n'
                 '\t\t\t"NamespaceId": "aaaa", "ItemId": "bbbb", "AppName": "cccc", "AppVersion": "1.0"\n\t\t},\n'
                 '\t\t{\n\t\t\t"InstallLocation": "%s",\n\t\t\t"NamespaceId": "%s",\n\t\t\t"ItemId": "%s",\n'
                 '\t\t\t"ArtifactId": "x", "AppVersion": "1.2.3", "AppName": "%s"\n\t\t}\n\t]\n}\n'
                 % (loc, ns, item, app))


def egs_manifest(programdata, location, incomplete=False, name="ABCD.item"):
    p = programdata / "Epic/EpicGamesLauncher/Data/Manifests" / name
    p.parent.mkdir(parents=True, exist_ok=True)
    # With a byte order mark, which Ironwail's JSON_Parse skips.
    p.write_text('\ufeff{"FormatVersion": 0, "bIsIncompleteInstall": %s, "LaunchExecutable": "Quake_x64_steam.exe",'
                 ' "InstallLocation": "%s", "CatalogNamespace": "f57987ad149c43b3a7a66a7f10828f92",'
                 ' "CatalogItemId": "19e3c0be6d6c4d4b84b1bc2248f94b43", "AppName": "18161d3ef68e4166968036626d173f25",'
                 ' "InstallSize": 1e9, "Tags": [true, false, null, -1.5e-3, {"a": []}]}\n'
                 % ("true" if incomplete else "false", location), encoding="utf-8")


def locate(exe, base="-", home="-", steam="-", gog="-", gog_enh="-", programdata="-", search=SEARCH_ALL,
           flavor=ASK):
    r = subprocess.run([str(exe), "locate", str(base), str(home), str(steam), str(gog), str(gog_enh),
                        str(programdata), str(search), str(flavor)], capture_output=True, text=True)
    if r.returncode:
        return None, "locate crashed: " + r.stderr
    from_, found, path = r.stdout.rstrip("\n").split(" ", 2)
    return (int(from_), int(found), path), None


def scenario_checks(exe, td):
    """The fixtures, each built fresh in its own folder."""
    errs = []
    n = [0]

    def fresh():
        n[0] += 1
        d = Path(td) / ("case%02d" % n[0])
        if d.exists():
            shutil.rmtree(d)
        d.mkdir()
        return d

    def expect(name, got, want_from, want_suffix, want_found=None):
        res, err = got
        if err:
            errs.append("%s: %s" % (name, err))
            return
        f, found, path = res
        if f != FROM[want_from] or not path.endswith(want_suffix):
            errs.append("%s: got (%d, %s), want (%s, ...%s)" % (name, f, path, want_from, want_suffix))
        if want_found is not None and found != want_found:
            errs.append("%s: found flavours %d, want %d" % (name, found, want_found))

    # Steam under each of its four home folders, with the library elsewhere.
    for sub in [".steam/steam", ".local/share/Steam", ".var/app/com.valvesoftware.Steam/.steam/steam",
                ".var/app/com.valvesoftware.Steam/.local/share/Steam"]:
        d = fresh()
        make_steam(d / "home" / sub, d / "SteamLibrary")
        expect("Steam in ~/" + sub, locate(exe, home=d / "home"), "STEAM",
               "SteamLibrary/steamapps/common/Quake/Id1/PAK0.PAK")

    # Windows' registry root, a library path with a quote and a backslash
    # that VDF escapes, and Quake in the second library.
    d = fresh()
    lib = d / 'Lib "x" \\ y'
    make_steam(d / "Steam", lib, other_lib=d / "Other")
    expect("Steam via the registry root, escaped path, second library",
           locate(exe, steam=d / "Steam"), "STEAM", 'Lib "x" \\ y/steamapps/common/Quake/Id1/PAK0.PAK')

    # An app id listed outside "apps" is not an install; nor is another app.
    d = fresh()
    make_steam(d / "Steam", d / "Lib", appid="2311")
    expect("Steam without app 2310", locate(exe, steam=d / "Steam"), "NONE", "")

    # A manifest with no installdir is a miss, not a crash.
    d = fresh()
    make_steam(d / "Steam", d / "Lib", installdir=None)
    expect("Steam manifest without installdir", locate(exe, steam=d / "Steam"), "NONE", "")

    # Native Steam without Quake does not hide Flatpak Steam with it.
    d = fresh()
    make_steam(d / "home/.steam/steam", d / "Native", appid="9999")
    make_steam(d / "home/.var/app/com.valvesoftware.Steam/.local/share/Steam", d / "Flat")
    expect("Flatpak Steam after a native Steam without Quake", locate(exe, home=d / "home"), "STEAM",
           "Flat/steamapps/common/Quake/Id1/PAK0.PAK")

    # Steam's original id1 broken: its rerelease folder.
    d = fresh()
    make_steam(d / "Steam", d / "Lib", orig=NOT_QUAKE, rerelease=QUAKE_PAK)
    expect("Steam rerelease when the original is not Quake", locate(exe, steam=d / "Steam"),
           "STEAM_RERELEASE", "steamapps/common/Quake/rerelease/id1/pak0.pak")

    # GOG, Quake then Quake Enhanced.
    d = fresh()
    make_pak(d / "GOG Games/Quake/id1/PAK0.PAK", QUAKE_PAK)
    make_pak(d / "GOG Games/Quake Enhanced/id1/pak0.pak", QUAKE_PAK)
    expect("GOG", locate(exe, gog=d / "GOG Games/Quake", gog_enh=d / "GOG Games/Quake Enhanced"),
           "GOG", "GOG Games/Quake/id1/PAK0.PAK")
    expect("GOG Enhanced alone", locate(exe, gog_enh=d / "GOG Games/Quake Enhanced"),
           "GOG_ENHANCED", "Quake Enhanced/id1/pak0.pak")

    # Epic, from LauncherInstalled.dat (escaped JSON path), and from a
    # manifest when the launcher file is missing; an incomplete install and
    # another game's record are skipped.
    d = fresh()
    make_pak(d / "Epic Games/Quake/id1/pak0.pak", QUAKE_PAK)
    egs_launcher(d / "ProgramData", d / "Epic Games/Quake")
    expect("Epic via LauncherInstalled.dat", locate(exe, programdata=d / "ProgramData"), "EPIC",
           "Epic Games/Quake/id1/pak0.pak")
    d = fresh()
    make_pak(d / "EGS/Quake/id1/pak0.pak", QUAKE_PAK)
    make_pak(d / "EGS/Half/id1/pak0.pak", QUAKE_PAK)
    egs_manifest(d / "ProgramData", d / "EGS/Half", incomplete=True, name="0000.item")
    egs_manifest(d / "ProgramData", d / "EGS/Quake", name="1111.item")
    expect("Epic via a manifest, skipping an incomplete install", locate(exe, programdata=d / "ProgramData"),
           "EPIC", "EGS/Quake/id1/pak0.pak")
    d = fresh()
    make_pak(d / "EGS/Other/id1/pak0.pak", QUAKE_PAK)
    egs_launcher(d / "ProgramData", d / "EGS/Other", ids=("a", "b", "c"))
    expect("Epic record of another game", locate(exe, programdata=d / "ProgramData"), "NONE", "")

    # The order, every place present, peeled off one at a time.
    d = fresh()
    base = d / "hexen2"
    make_pak(base / "data1/pak0.pak", NOT_QUAKE)
    make_pak(base / "id1/PAK0.PAK", QUAKE_PAK)
    game = make_steam(d / "home/.local/share/Steam", d / "Lib", rerelease=QUAKE_PAK)
    make_pak(d / "GOG/id1/PAK0.PAK", QUAKE_PAK)
    make_pak(d / "GOGE/id1/pak0.pak", QUAKE_PAK)
    make_pak(d / "Epic/id1/pak0.pak", QUAKE_PAK)
    egs_launcher(d / "PD", d / "Epic")
    every = dict(base=base, home=d / "home", gog=d / "GOG", gog_enh=d / "GOGE", programdata=d / "PD")
    expect("order 1: the Hexen II folder first", locate(exe, **every), "BASEDIR", "hexen2/id1/PAK0.PAK")
    expect("-steam skips the Hexen II folder", locate(exe, search=SEARCH_STEAM, **every), "STEAM", "Id1/PAK0.PAK")
    expect("-gog -epic", locate(exe, search=SEARCH_GOG | SEARCH_EPIC, **every), "GOG", "GOG/id1/PAK0.PAK")
    expect("-epic", locate(exe, search=SEARCH_EPIC, **every), "EPIC", "Epic/id1/pak0.pak")
    expect("-nosteam -nogog", locate(exe, search=SEARCH_BASEDIR | SEARCH_EPIC, **every), "BASEDIR", "")
    make_pak(base / "id1/PAK0.PAK", NOT_QUAKE)
    expect("order 2: a Hexen II folder id1 that is not Quake is skipped", locate(exe, **every), "STEAM",
           "Quake/Id1/PAK0.PAK")
    make_pak(game / "Id1/PAK0.PAK", NOT_QUAKE)
    expect("order 3: GOG's original before Steam's rerelease", locate(exe, **every), "GOG", "GOG/id1/PAK0.PAK")
    make_pak(d / "GOG/id1/PAK0.PAK", NOT_QUAKE)
    expect("order 4: Steam's rerelease", locate(exe, **every), "STEAM_RERELEASE", "rerelease/id1/pak0.pak")
    shutil.rmtree(d / "home")
    expect("order 5: GOG Enhanced", locate(exe, **every), "GOG_ENHANCED", "GOGE/id1/pak0.pak")
    shutil.rmtree(d / "GOGE")
    expect("order 6: Epic", locate(exe, **every), "EPIC", "Epic/id1/pak0.pak")
    shutil.rmtree(d / "PD")
    expect("nothing is Quake: the first PAK0.PAK, to say so", locate(exe, **every), "BASEDIR",
           "hexen2/id1/PAK0.PAK")
    shutil.rmtree(base / "id1")
    expect("nothing is Quake, no Hexen II id1: GOG's", locate(exe, **every), "GOG", "GOG/id1/PAK0.PAK")
    shutil.rmtree(d / "GOG")
    expect("nothing at all", locate(exe, **every), "NONE", "")
    make_pak(base / "ID1/pak0.pak", QUAKE_PAK)
    expect("ID1/pak0.pak in the Hexen II folder", locate(exe, base=base), "BASEDIR", "hexen2/ID1/pak0.pak")

    # Not asked which to play, any original wins over the 2021 rerelease's
    # pak0 wherever it sits, so a setup from before #1191 keeps its original;
    # a rerelease is taken only when there is no original.
    d = fresh()
    base = d / "hexen2"
    make_pak(base / "id1/pak0.pak", RERELEASE)
    make_steam(d / "home/.local/share/Steam", d / "Lib", rerelease=RERELEASE)
    make_pak(d / "GOGE/id1/pak0.pak", RERELEASE)
    every = dict(base=base, home=d / "home", gog_enh=d / "GOGE")
    expect("a rerelease in the Hexen II folder loses to Steam's original", locate(exe, **every), "STEAM",
           "Quake/Id1/PAK0.PAK")
    shutil.rmtree(d / "Lib/steamapps/common/Quake/Id1")
    expect("only rereleases: the first, to say it is unsupported", locate(exe, **every), "BASEDIR",
           "hexen2/id1/pak0.pak")
    make_pak(base / "id1/pak0.pak", NOT_QUAKE)
    expect("a rerelease beats a PAK that is not Quake", locate(exe, **every), "STEAM_RERELEASE",
           "rerelease/id1/pak0.pak")

    errs += flavor_checks(exe, fresh, expect)

    # pak_quake against fs_load_pack_file's refusals.
    def pak(name, body):
        p = Path(td) / name
        p.write_bytes(body)
        r = subprocess.run([str(exe), "pak", str(p)], capture_output=True, text=True)
        return r.stdout.strip()
    good = Path(td) / "good.pak"
    make_pak(good, QUAKE_PAK)
    g = good.read_bytes()
    rere = Path(td) / "rerelease.pak"
    make_pak(rere, RERELEASE)
    for name, body, want in [
        ("good", g, "2"),
        ("rerelease", rere.read_bytes(), "1"),
        ("no progs", None, "0"),
        ("not PACK", b"PACX" + g[4:], "0"),
        ("directory past the end", g[:-1], "0"),
        ("ragged directory", g[:4] + struct.pack("<ii", struct.unpack("<i", g[4:8])[0], 64 * 4 - 1) + g[12:], "0"),
        ("entry past the end", g[:-8] + struct.pack("<ii", 10 ** 6, 4), "2"),   # player.mdl, not needed
        ("empty", b"", "0"),
    ]:
        if body is None:
            p = Path(td) / "noprogs.pak"
            make_pak(p, ["maps/e1m1.bsp", "gfx/palette.lmp"])
            body = p.read_bytes()
        got = pak(name.replace(" ", "_") + ".pak", body)
        if got != want:
            errs.append("pak_quake(%s) = %s, want %s" % (name, got, want))
    bad_progs = Path(td) / "badprogs.pak"
    make_pak(bad_progs, QUAKE_PAK[:3])
    b = bytearray(bad_progs.read_bytes())
    struct.pack_into("<ii", b, len(b) - 64 * 1 + 56, 10 ** 6, 4)    # progs.dat past the end
    if pak("badprogs2.pak", bytes(b)) != "0":
        errs.append("pak_quake takes a progs.dat that lies outside the file")
    return errs


def flavor_checks(exe, fresh, expect):
    """Both the original and the rerelease found: which one each flavour
    takes, and that `found` reports both, which is when Mods > Quake asks
    (Ironwail's ChooseQuakeFlavor)."""
    errs = []

    # One Steam install: its Id1 and its rerelease folder.
    d = fresh()
    make_steam(d / "Steam", d / "Lib", rerelease=RERELEASE)
    for flavor, want, suffix in ((ASK, "STEAM", "Quake/Id1/PAK0.PAK"),
                                 (ORIGINAL, "STEAM", "Quake/Id1/PAK0.PAK"),
                                 (REMASTERED, "STEAM_RERELEASE", "rerelease/id1/pak0.pak")):
        expect("Steam holding both, flavour %d" % flavor, locate(exe, steam=d / "Steam", flavor=flavor),
               want, suffix, BOTH)
    # Narrowed to a store that has only one of them: no choice to make.
    make_pak(d / "GOGE/id1/pak0.pak", RERELEASE)
    expect("-gog with only GOG Enhanced: the rerelease, not both",
           locate(exe, steam=d / "Steam", gog_enh=d / "GOGE", search=SEARCH_GOG, flavor=ORIGINAL),
           "GOG_ENHANCED", "GOGE/id1/pak0.pak", FOUND_RERELEASE)

    # Across stores, as Ironwail fills `original` and `remastered` from
    # different ones: GOG's original and Steam's rerelease.
    d = fresh()
    make_steam(d / "Steam", d / "Lib", orig=NOT_QUAKE, rerelease=RERELEASE)
    make_pak(d / "GOG/id1/PAK0.PAK", QUAKE_PAK)
    make_pak(d / "GOGE/id1/pak0.pak", RERELEASE)
    make_pak(d / "Epic/id1/pak0.pak", RERELEASE)
    egs_launcher(d / "PD", d / "Epic")
    every = dict(steam=d / "Steam", gog=d / "GOG", gog_enh=d / "GOGE", programdata=d / "PD")
    expect("across stores, not asked: GOG's original", locate(exe, **every), "GOG", "GOG/id1/PAK0.PAK", BOTH)
    expect("across stores, remastered: the first rerelease, Steam's", locate(exe, flavor=REMASTERED, **every),
           "STEAM_RERELEASE", "rerelease/id1/pak0.pak", BOTH)
    expect("remastered, -nosteam: GOG Enhanced before Epic",
           locate(exe, flavor=REMASTERED, search=SEARCH_ALL & ~SEARCH_STEAM, **every),
           "GOG_ENHANCED", "GOGE/id1/pak0.pak", BOTH)
    expect("remastered, -epic: Epic's, the only Quake there",
           locate(exe, flavor=REMASTERED, search=SEARCH_EPIC, **every), "EPIC", "Epic/id1/pak0.pak",
           FOUND_RERELEASE)

    # The flavour asked for is missing: the other one, never nothing.
    d = fresh()
    make_steam(d / "Steam", d / "Lib")
    expect("remastered with only the original", locate(exe, steam=d / "Steam", flavor=REMASTERED),
           "STEAM", "Quake/Id1/PAK0.PAK", FOUND_ORIGINAL)
    d = fresh()
    make_steam(d / "Steam", d / "Lib", quake_files=False, rerelease=RERELEASE)
    expect("original with only the rerelease", locate(exe, steam=d / "Steam", flavor=ORIGINAL),
           "STEAM_RERELEASE", "rerelease/id1/pak0.pak", FOUND_RERELEASE)

    # A pak that is not Quake's ranks below either flavour, whichever is
    # asked for, and is in neither bit.
    d = fresh()
    base = d / "hexen2"
    make_pak(base / "id1/PAK0.PAK", NOT_QUAKE)
    make_steam(d / "Steam", d / "Lib", quake_files=False, rerelease=RERELEASE)
    expect("remastered: a rerelease over a Hexen II id1 that is not Quake",
           locate(exe, base=base, steam=d / "Steam", flavor=REMASTERED), "STEAM_RERELEASE",
           "rerelease/id1/pak0.pak", FOUND_RERELEASE)
    shutil.rmtree(d / "Lib/steamapps/common/Quake/rerelease")
    make_pak(d / "Lib/steamapps/common/Quake/Id1/PAK0.PAK", QUAKE_PAK)
    expect("remastered: the original over a Hexen II id1 that is not Quake",
           locate(exe, base=base, steam=d / "Steam", flavor=REMASTERED), "STEAM", "Quake/Id1/PAK0.PAK",
           FOUND_ORIGINAL)
    shutil.rmtree(d / "Lib")
    expect("nothing that is Quake: no flavour found", locate(exe, base=base, steam=d / "Steam", flavor=REMASTERED),
           "BASEDIR", "hexen2/id1/PAK0.PAK", 0)

    # The pak decides the flavour, not the folder: a rerelease id1 in the
    # Hexen II folder is the rerelease, and comes first among rereleases.
    d = fresh()
    base = d / "hexen2"
    make_pak(base / "id1/pak0.pak", RERELEASE)
    make_steam(d / "Steam", d / "Lib", rerelease=RERELEASE)
    expect("Hexen II folder rerelease, remastered", locate(exe, base=base, steam=d / "Steam", flavor=REMASTERED),
           "BASEDIR", "hexen2/id1/pak0.pak", BOTH)
    expect("Hexen II folder rerelease, original: Steam's original",
           locate(exe, base=base, steam=d / "Steam", flavor=ORIGINAL), "STEAM", "Quake/Id1/PAK0.PAK", BOTH)
    return errs


# ------------------------------------------------------------ VDF corpus

VDF_CORPUS = [
    '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"C:\\\\Program Files (x86)\\\\Steam"\n'
    '\t\t"apps"\n\t\t{\n\t\t\t"2310"\t\t"1"\n\t\t}\n\t}\n}\n',
    '"a" "b"',
    '"a" { "b" "c" "d" { "e" "f" } }',
    '"esc" "\\\'\\"\\?\\\\\\a\\b\\f\\n\\r\\t\\v"',
    '"bad" "\\x"',
    '"unterminated',
    '"a" "b" junk',
    '"a" { "b" "c" ',
    '"a" { } }',
    '"a"',
    '{ "a" "b" }',
    '',
    ' \t\r\n\f\v',
    '"a"\x00"b"',
    '"a" "b\x00c"',
    '"x" {' * 300 + '}' * 300,
    '"x" {' * 255 + '"k" "v"' + '}' * 255,
    '"a" { "b" "c" } "d" "e"',
    '"" ""',
    '"a" {"b"{"c""d"}}',
    '"a" { x "b" "c" }',
    '"a" { "b" "c" x }',
    '"a" { "b" { } "c" "d" } "e" { "f" "g" }',
]


def vdf_inputs():
    rng = random.Random(1186)
    alphabet = [' ', '\t', '\n', '"', '"', '"', '{', '}', '\\', 'n', 'a', '0', 'x', '\x00', '\\"']
    out = list(VDF_CORPUS)
    for _ in range(400):
        out.append("".join(rng.choice(alphabet) for _ in range(rng.randint(0, 40))))
    return out


def vdb_differential(c_exe, rust_exe, td):
    errs = []
    for i, text in enumerate(vdf_inputs()):
        p = Path(td) / ("vdf%03d.vdf" % i)
        p.write_bytes(text.encode("latin-1"))
        c = subprocess.run([str(c_exe), str(p)], capture_output=True)
        r = subprocess.run([str(rust_exe), "vdb", str(p)], capture_output=True)
        if r.returncode or c.returncode:
            errs.append("vdf %d: exit C %d, Rust %d" % (i, c.returncode, r.returncode))
        elif c.stdout != r.stdout:
            errs.append("vdf %d %r: C\n%s\nRust\n%s" % (i, text[:60], c.stdout.decode(), r.stdout.decode()))
        if len(errs) > 3:
            break
    return errs


# ---------------------------------------------------------- source checks

def source_checks(srcs):
    errs = []
    rs, store, menu, h, sc, cmake = (srcs[k] for k in ("quakefs", "store", "menu", "h", "store_c", "cmake"))

    # quake_path, when set, beats every store; unset, it searches them.
    locate_fn = function(rs, "unsafe fn fs_quake_locate(setting: *const c_char, out: &mut [c_char; MAX_OSPATH]) -> bool")
    unset, _, rest = locate_fn.partition("FS_QUAKE_PATH_RELATIVE =>")
    if "quakestore::pick(&dirs[..count], flavor, out, &mut seen);" not in unset:
        errs.append("an unset quake_path no longer picks among the store candidates by flavour")
    if "quakestore::" in rest.replace("quakestore::FROM_PATH", ""):
        errs.append("a set quake_path consults the stores")
    defaults = function(rs, "unsafe fn fs_quake_default_dirs(")
    if "quakestore::candidates(FS_GetBasedir(), &quakestore::os_roots(), fs_quake_search(), dirs)" not in defaults:
        errs.append("fs_quake_default_dirs does not search the basedir and the stores")
    search = function(rs, "unsafe fn fs_quake_search() -> u32")
    for sw in ("-steam", "-gog", "-epic", "-egs", "-nosteam", "-nogog", "-noegs", "-noepic"):
        if 'c"%s"' % sw not in search:
            errs.append("fs_quake_search ignores %s" % sw)
    if 'quakestore::find_pak0(setting, out)' not in function(rs, "unsafe fn fs_quake_find("):
        errs.append("a quake_path folder is searched for PAK0.PAK some other way than the stores'")
    if "FS_QUAKE_PROBE_FROM = FS_QUAKE_FROM;" not in function(rs, 'pub unsafe extern "C" fn FS_QuakeProbe('):
        errs.append("FS_QuakeProbe does not record where it found the PAK")
    if "FS_QUAKE_PROBE_FOUND = FS_QUAKE_FOUND;" not in function(rs, 'pub unsafe extern "C" fn FS_QuakeProbe('):
        errs.append("FS_QuakeProbe does not record which flavours it found")

    # The constants agree across the boundary.
    rust_from = dict(re.findall(r"pub const FROM_(\w+): c_int = (\d+);", store))
    c_from = dict(re.findall(r"#define\s+FS_QUAKE_FROM_(\w+)\s+(\d+)", h))
    if not rust_from or rust_from != c_from:
        errs.append("FS_QUAKE_FROM_* %s != quakestore FROM_* %s" % (c_from, rust_from))
    for kind, ty in (("FLAVOR", "c_int"), ("FOUND", "u32")):
        r = dict(re.findall(r"pub const %s_(\w+): %s = (\d+);" % (kind, ty), store))
        c = dict(re.findall(r"#define\s+FS_QUAKE_%s_(\w+)\s+(\d+)" % kind, h))
        if not r or r != c:
            errs.append("FS_QUAKE_%s_* %s != quakestore %s_* %s" % (kind, c, kind, r))
    rust_roots = dict(re.findall(r"const ROOT_(\w+): c_int = (\d+);", store))
    c_roots = dict(re.findall(r"#define\s+QUAKE_STORE_(\w+)\s+(\d+)", sc))
    if not rust_roots or rust_roots != c_roots:
        errs.append("QUAKE_STORE_* %s != quakestore ROOT_* %s" % (c_roots, rust_roots))
    if "int FS_QuakeFoundFrom (void);" not in h:
        errs.append("quakefs.h does not declare FS_QuakeFoundFrom")

    # The store ids are Ironwail's.
    orig_h = ORIG_H.read_text()
    ids = dict(re.findall(r'#define\s+(QUAKE_\w+)\s+"?([0-9a-f]+)"?', orig_h))
    for name in ("QUAKE_STEAM_APPID", "QUAKE_EGS_NAMESPACE", "QUAKE_EGS_ITEM_ID", "QUAKE_EGS_APP_NAME"):
        if 'const %s: &[u8] = b"%s";' % (name, ids.get(name)) not in store:
            errs.append("%s is not steam.h's %s" % (name, ids.get(name)))
    for key in ('L"Software\\\\Valve\\\\Steam", L"SteamPath"',
                'GOG.com\\\\Games\\\\1435828198", L"path"', 'GOG.com\\\\Games\\\\1739637082", L"path"',
                "CSIDL_COMMON_APPDATA"):
        if key not in sc:
            errs.append("quakefs_store.c lost %s" % key)
    if not re.search(r"#if defined\(__EMSCRIPTEN__\)\s*\(void\) which;\s*return 0;", sc):
        errs.append("the browser build looks for stores")
    if "${RUST_ENGINE_RS_DIR}/quakefs_store.c" not in cmake:
        errs.append("quakefs_store.c is not compiled into the engine")

    # The menu says which install it found.
    found = function(menu, "static const char *M_QuakeFoundText (void)")
    for case, text in (("STEAM", "Found Quake (Steam)"), ("STEAM_RERELEASE", "Found Quake (Steam rerelease)"),
                       ("GOG", "Found Quake (GOG)"), ("GOG_ENHANCED", "Found Quake (GOG Enhanced)"),
                       ("EPIC", "Found Quake (Epic Games Store)"),
                       ("BASEDIR", "Found id1 in the Hexen II folder")):
        if not re.search(r"case FS_QUAKE_FROM_%s:\s*return \"%s\";" % (case, re.escape(text)), found):
            errs.append("the menu does not say %r" % text)
    # Steam's Quake is the registered release; the store must still show.
    for case, text in (("STEAM", "Found registered Quake (Steam)"), ("GOG", "Found registered Quake (GOG)")):
        if not re.search(r"case FS_QUAKE_FROM_%s:\s*return \"%s\";" % (case, re.escape(text)), found):
            errs.append("the menu does not say %r" % text)
    for line in re.findall(r'return "([^"]+)";', found):
        if len(line) > (320 - 48) // 8 - 1:
            errs.append("%r is wider than the menu's text column" % line)
    if "quake_from = FS_QuakeFoundFrom ();" not in function(menu, "static int M_QuakeProbe (void)"):
        errs.append("the menu does not ask where the probe found Quake")
    return errs


def check(srcs, c_exe, td, tag):
    errs = source_checks(srcs)
    if errs:
        return "\n".join(errs)
    exe, err = build_rust(srcs["store"], td, tag)
    if err:
        return err
    fixtures = Path(td) / ("fx_" + tag)
    fixtures.mkdir()
    errs = scenario_checks(exe, fixtures)
    errs += vdb_differential(c_exe, exe, fixtures)
    return "\n".join(errs) or None


MUTANTS = [
    ("GOG searched before Steam", "store",
     "    if has_steam {\n        push(&[path_bytes(&steam)], FROM_STEAM);\n    }\n"
     "    if search & SEARCH_GOG != 0 && roots.gog[0] != 0 {\n        push(&[path_bytes(&roots.gog)], FROM_GOG);\n    }\n",
     "    if search & SEARCH_GOG != 0 && roots.gog[0] != 0 {\n        push(&[path_bytes(&roots.gog)], FROM_GOG);\n    }\n"
     "    if has_steam {\n        push(&[path_bytes(&steam)], FROM_STEAM);\n    }\n", 1),
    ("a rerelease ahead of GOG's original (#1191)", "store",
     "    if search & SEARCH_GOG != 0 && roots.gog[0] != 0 {\n        push(&[path_bytes(&roots.gog)], FROM_GOG);\n    }\n"
     "    if has_steam {\n        push(&[path_bytes(&steam), b\"/rerelease\"], FROM_STEAM_RERELEASE);\n    }\n",
     "    if has_steam {\n        push(&[path_bytes(&steam), b\"/rerelease\"], FROM_STEAM_RERELEASE);\n    }\n"
     "    if search & SEARCH_GOG != 0 && roots.gog[0] != 0 {\n        push(&[path_bytes(&roots.gog)], FROM_GOG);\n    }\n", 1),
    ("Steam's rerelease folder dropped", "store",
     '        push(&[path_bytes(&steam), b"/rerelease"], FROM_STEAM_RERELEASE);\n', "", 1),
    ("a PAK0.PAK that is not Quake's is taken", "store",
     "        let kind = pak_quake(pak.as_ptr());", "        let kind = PAK_ORIGINAL;", 1),
    ("a rerelease pak0 ranks with the original (#1191)", "store",
     "        15 => PAK_RERELEASE,", "        15 => PAK_ORIGINAL,", 1),
    ("the first rerelease is not kept over a later one", "store",
     "        if r > best_rank {", "        if r >= best_rank {", 1),
    ("remastered still prefers the original", "store",
     "        (PAK_RERELEASE, FLAVOR_REMASTERED) => 2,", "        (PAK_RERELEASE, FLAVOR_REMASTERED) => 1,", 1),
    ("remastered ranks the original with a PAK that is not Quake's", "store",
     "        (PAK_ORIGINAL, FLAVOR_REMASTERED) => 1,", "        (PAK_ORIGINAL, FLAVOR_REMASTERED) => 0,", 1),
    ("not asked plays the rerelease", "store",
     "FLAVOR_REMASTERED) =>", "FLAVOR_REMASTERED | FLAVOR_ASK) =>", 2),
    ("original plays the rerelease", "store",
     "FLAVOR_REMASTERED) =>", "FLAVOR_REMASTERED | FLAVOR_ORIGINAL) =>", 2),
    ("a rerelease is not reported found", "store",
     "            PAK_RERELEASE => FOUND_RERELEASE,", "            PAK_RERELEASE => 0,", 1),
    ("an original is not reported found", "store",
     "            PAK_ORIGINAL => FOUND_ORIGINAL,", "            PAK_ORIGINAL => 0,", 1),
    ("a pak that is not Quake's is reported as the original", "store",
     "            _ => 0,\n        };", "            _ => FOUND_ORIGINAL,\n        };", 1),
    ("the search stops at the first original, before seeing a rerelease", "store",
     "            best_rank = r;\n", "            best_rank = r;\n            if kind == PAK_ORIGINAL {\n                break;\n            }\n", 1),
    ("found is not cleared", "store", "    *found = 0;\n", "", 1),
    ("the probe drops which flavours it found", "quakefs",
     "    FS_QUAKE_PROBE_FOUND = FS_QUAKE_FOUND;\n", "", 1),
    ("an unset quake_path ignores the flavour", "quakefs",
     "quakestore::pick(&dirs[..count], flavor, out, &mut seen);",
     "quakestore::pick(&dirs[..count], quakestore::FLAVOR_ASK, out, &mut seen);", 1),
    ("Steam's Id1 spelling dropped", "store",
     '    b"Id1/PAK0.PAK",\n', "", 1),
    ("Flatpak Steam dropped", "store",
     '    b"/.var/app/com.valvesoftware.Steam/.local/share/Steam",\n', "", 1),
    ("only the first valid Steam folder is read", "store",
     "            if join(&mut dir, &[home, sub]) && steam_find_game(path_bytes(&dir), QUAKE_STEAM_APPID, out) {\n"
     "                return true;\n            }",
     "            if join(&mut dir, &[home, sub]) && Sys_FileType(dir.as_ptr()) == FS_ENT_DIRECTORY {\n"
     "                return steam_find_game(path_bytes(&dir), QUAKE_STEAM_APPID, out);\n            }", 1),
    ("an app id outside \"apps\" counts", "store",
     ' && s(path[2]) == b"apps"', "", 1),
    ("VDF \\n unescapes to n", "store",
     "                    b'n' => b'\\n',\n                    b'r' => b'\\r',\n                    b't' => b'\\t',\n                    b'v' => 0x0b,",
     "                    b'n' => b'n',\n                    b'r' => b'\\r',\n                    b't' => b'\\t',\n                    b'v' => 0x0b,", 1),
    ("a stray character after a node's entries is accepted", "store",
     "                if self.at(self.pos) != 0 {\n                    return false;\n                }",
     "                if self.at(self.pos) != 0 {\n                    self.pos += 1;\n                }", 1),
    ("an incomplete Epic install is taken", "store",
     'json_find_bool(b, root, b"bIsIncompleteInstall") != Some(true)', "true", 1),
    ("any Epic app is taken", "store",
     "            Some(n) if &v[..n] == want => {}", "            Some(_) => {}", 1),
    ("-steam does not skip the Hexen II folder", "store",
     "    if search & SEARCH_BASEDIR != 0 && !basedir.is_null() {", "    if !basedir.is_null() {", 1),
    ("a JSON byte order mark is refused", "store",
     'let bom = if b.starts_with(b"\\xef\\xbb\\xbf") { 3 } else { 0 };', "let bom = 0;", 1),
    ("a JSON \\/ is not unescaped", "store", "                    b'/' => b'/',", "                    b'/' => b'\\\\',", 1),
    ("progs.dat need not be inside the file", "store",
     "            if pos < 0 || len < 0 || pos + len > size {\n                continue;\n            }", "", 1),
    ("a set quake_path searches the stores", "quakefs",
     "        _ => fs_quake_find(setting, out),\n    };",
     "        _ => fs_quake_find(setting, out) || quakestore::pick(&[], 0, out, &mut 0) != 0,\n    };", 1),
    ("a registered Steam install hides the store", "menu",
     '\t\tcase FS_QUAKE_FROM_STEAM:\treturn "Found registered Quake (Steam)";\n', "", 1),
    ("the menu forgets which store", "menu",
     '\tcase FS_QUAKE_FROM_GOG:\t\t\treturn "Found Quake (GOG)";\n', "", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:70], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


def main():
    srcs = {"store": STORE.read_text(), "quakefs": QUAKEFS.read_text(), "menu": MENU.read_text(),
            "h": QUAKEFS_H.read_text(), "store_c": STORE_C.read_text(), "cmake": CMAKE.read_text()}
    no_mutants = "--no-mutants" in sys.argv
    with tempfile.TemporaryDirectory() as td:
        c_exe = build_c(td)
        err = check(srcs, c_exe, td, "real")
        if err:
            sys.exit("FAIL:\n" + err)
        if no_mutants:
            print("PASS Steam, GOG and Epic Quake installs are found (#1186), mutants skipped")
            return
        missed = []
        for i, (name, which, old, new, count) in enumerate(MUTANTS):
            if not check(apply(srcs, which, old, new, count), c_exe, td, "m%02d" % i):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS Steam, GOG and Epic Quake installs are found (#1186): %d VDF inputs match Ironwail, "
          "%d mutants caught" % (len(vdf_inputs()), len(MUTANTS)))


if __name__ == "__main__":
    main()
