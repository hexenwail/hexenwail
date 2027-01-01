#!/usr/bin/env python3
"""Every file the engine opens goes through one UTF-8 path helper (#647).

On Windows the engine's paths are UTF-8: sys_win.rs and Sys_GetExeDir
(sys_files.rs) build them from
GetCurrentDirectoryW / GetModuleFileNameW, and the Sys_* file calls decode
them with CP_UTF8 for the W APIs.  The C runtime's fopen, open and stat read
their path in the ANSI codepage instead, so one of them left on a path under
a non-ASCII install directory fails, or opens some other file.  This pins:

  - no bare fopen( in engine C outside a named
    list of vendored headers (stb_image_write is pinned by
    test_stbiw_utf8.py; the others' file-open entry points are unused);
  - the Rust archive routes fs_fopen to Sys_fopen on Windows and to libc
    elsewhere; only sys_files.rs uses the narrow CRT or _wfopen directly;
  - sys_files.rs's Windows half calls _wfopen / _wopen / _wstat64 on a CP_UTF8
    conversion, the helpers are declared in sys.h, and the file is compiled
    into the Hexen II targets and hwsv;
  - Sys_GetExeDir uses the W calls and CP_UTF8; no Windows C adapter calls
    an ANSI-macro file API. scripts/check-rust-sys-win.sh exercises basedir
    and the strict UTF-8 / ANSI fallback against the three C originals;
  - the open/stat/third-party stragglers: qconsole.log (debuglog.rs), the Maps
    menu's resume stat (menu.c), SF_FileExists (soundfont.rs), and the paths
    handed to libTiMidity, which opens with the ANSI fopen (timidity.rs);
  - the differential harnesses that compile cmd.c and quakefs.c define the
    Sys_fopen those now call.

Every run also applies a list of mutations to the sources in memory and
requires each to be caught, plus controls that must still pass, so a check
that has gone blind fails here.  Stock python3, no compiler; extended.yml.

  python3 tools/test_sys_fopen_utf8.py
"""
from functools import cache
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]

HELPER = "engine/rust/src/sys_files.rs"
ABI = "engine/rust/src/lib.rs"
WIN_PATH = "engine/rust/src/win_path.rs"
SYS_H = "engine/h2shared/sys.h"
CMAKE = "engine/CMakeLists.txt"
SYS_WIN = (
    "engine/rust/src/sys_win.rs",
    "engine/rust/sys_win_target.c",
    WIN_PATH,
)
DEBUGLOG = "engine/rust/src/debuglog.rs"
MENU = "engine/hexen2/menu.c"
SOUNDFONT = "engine/rust/audio/src/soundfont.rs"
TIMIDITY = "engine/rust/audio/src/timidity.rs"
HARNESSES = (
    "engine/rust/cmd/tests/native.c",
    "engine/rust/quakefs/tests/session.c",
)
# Vendored single-header libraries, by name: a new one that calls fopen must
# be looked at, not waved through by a pattern.
VENDORED = {
    "engine/h2shared/stb_image.h",
    "engine/h2shared/stb_image_write.h",
}
# Host-side test programs: they run on Linux CI, never ship.
TEST_DIRS = re.compile(r"^engine/(tests|rust/[^/]+/tests)/")

ANSI_FILE_APIS = re.compile(
    r"\b(GetCurrentDirectory|GetModuleFileName|CreateDirectory|RemoveDirectory|"
    r"DeleteFile|MoveFile|MoveFileEx|GetFileAttributes|CopyFile|FindFirstFile|"
    r"FindNextFile)\s*\(")


@cache
def strip_c(t):
    """C source without comments or string/char literals, newlines kept."""
    out = []
    i, n = 0, len(t)
    while i < n:
        c = t[i]
        if t.startswith("/*", i):
            j = t.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * t.count("\n", i, j))
            i = j
        elif t.startswith("//", i):
            j = t.find("\n", i)
            i = n if j < 0 else j
        elif c in "\"'":
            j = i + 1
            while j < n and t[j] != c:
                j += 2 if t[j] == "\\" else 1
            out.append(c + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


@cache
def strip_rs(t):
    return re.sub(r"//[^\n]*", "", t)


def c_block(text, start):
    """The definition that begins with `start` (not a prototype), from there
    to its matching close brace, or None."""
    i = text.find(start)
    while i >= 0:
        j = text.find("{", i)
        if j >= 0 and ";" not in text[i:j]:
            break
        i = text.find(start, i + 1)
    if i < 0:
        return None
    depth = 0
    for k in range(j, len(text)):
        depth += {"{": 1, "}": -1}.get(text[k], 0)
        if depth == 0:
            return text[i:k + 1]
    return None


def load():
    src = {}
    for p in sorted((ROOT / "engine").rglob("*")):
        if p.suffix in (".c", ".h", ".rs") and p.is_file():
            src[p.relative_to(ROOT).as_posix()] = p.read_text(errors="replace")
    src[CMAKE] = (ROOT / CMAKE).read_text()
    return src


def check(src):
    f = []

    # 1. no bare fopen in engine C
    for path, text in src.items():
        if not path.endswith((".c", ".h")) or path in VENDORED or "fopen" not in text:
            continue
        if TEST_DIRS.match(path):
            continue
        for m in re.finditer(r"(?<![\w])fopen\s*\(", strip_c(text)):
            line = strip_c(text).count("\n", 0, m.start()) + 1
            f.append("%s:%d: bare fopen(, use Sys_fopen" % (path, line))

    # 2. Keep the narrow CRT available for Sys_fopen's ANSI fallback,
    # never as the Windows binding for engine paths.
    abi = strip_rs(src[ABI])
    for cfg, symbol in (("windows", "Sys_fopen"), ("not(windows)", "fopen")):
        route = rf"#\[cfg\({re.escape(cfg)}\)\]\s+pub use self::{symbol} as fs_fopen;"
        abi, matches = re.subn(route, "", abi)
        if matches != 1:
            f.append(f"{ABI}: fs_fopen must use {symbol} under cfg({cfg})")
    for path, text in src.items():
        if path == HELPER or not (path.startswith(("engine/rust/src/", "engine/rust/audio/src/")) and path.endswith(".rs")):
            continue
        if "fopen" not in text:
            continue
        t = strip_rs(text)
        if path == ABI:
            t = re.sub(r"\bpub fn fopen\s*\(", "", abi, count=1)
        if re.search(r"\bfopen\b", t):
            f.append("%s: raw CRT fopen bypasses Sys_fopen on Windows" % path)
        if re.search(r"\b_wfopen\b", t):
            f.append("%s: calls _wfopen itself instead of Sys_fopen" % path)

    # 3. the helper
    helper = strip_rs(src.get(HELPER, ""))
    win = c_block(helper, "#[cfg(windows)]\nmod platform") or ""
    if "use crate::libc_ffi::fopen;" not in helper or "|| fopen(path, mode)" not in win:
        f.append("%s: Sys_fopen must fall back to the narrow CRT, not itself" % HELPER)
    widen = c_block(win, "fn with_path<") or ""
    paths = strip_rs(src.get(WIN_PATH, ""))
    decode = c_block(paths, "fn wide_utf8(") or ""
    if "MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS," not in decode \
            or "wide_utf8(path, null_mut(), 0)" not in widen or "wide_utf8(path, dst, len)" not in widen:
        f.append("%s: with_path does not size and decode paths as strict UTF-8" % HELPER)
    for fn, call in (("Sys_fopen", "_wfopen"), ("Sys_open", "_wopen"),
                     ("Sys_FileMTime", "_wstat64")):
        body = c_block(win, "fn " + fn + "(") or ""
        if call + "(wpath," not in body or "with_path(path," not in body:
            f.append("%s: Windows %s does not call %s on the UTF-16 path" % (HELPER, fn, call))
    body = c_block(win, "fn Sys_NativePath(") or ""
    if "WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS" not in win \
            or "GetShortPathNameW" not in body or "to_acp(wpath," not in body:
        f.append("%s: Sys_NativePath does not convert to the ANSI codepage / 8.3 name" % HELPER)
    hdr = strip_c(src.get(SYS_H, ""))
    for decl in ("FILE *Sys_fopen (const char *path, const char *mode);",
                 "int Sys_open (const char *path, int flags, int mode);",
                 "int Sys_FileMTime (const char *path, int64_t *mtime);",
                 "const char *Sys_NativePath (const char *path, char *buf, size_t bufsize);"):
        if decl not in hdr:
            f.append("%s: missing %s" % (SYS_H, decl))
    cm = re.sub(r"#[^\n]*", "", src.get(CMAKE, ""))
    common = re.search(r"set\(RUST_ENGINE_COMMON_FEATURES\b([^)]*)\)", cm)
    if not common or "sys_files" not in common.group(1).split():
        f.append("%s: sys_files is not in the common Rust archive features" % CMAKE)
    for name in ("CLIENT", "H2DED", "HWSV"):
        features = re.search(r"set\(RUST_ENGINE_%s_FEATURES\b([^)]*)\)" % name, cm)
        if not features or "${RUST_ENGINE_COMMON_FEATURES}" not in features.group(1).split():
            f.append("%s: %s lacks the common Rust archive features" % (CMAKE, name))

    # 4. the W calls that make the paths UTF-8 in the first place
    for path in SYS_WIN:
        t = (strip_rs if path.endswith(".rs") else strip_c)(src.get(path, ""))
        for m in ANSI_FILE_APIS.finditer(t):
            f.append("%s: ANSI %s( takes a UTF-8 path, use the W form" % (path, m.group(1)))
        if re.search(r"\bWIN32_FIND_DATA\b", t):
            f.append("%s: WIN32_FIND_DATA is the ANSI find record" % path)
    body = c_block(win, "fn executable(") or ""
    module = c_block(paths, "fn module_name<") or ""
    encode = c_block(paths, "fn utf8(") or ""
    if "module_name::<PATH_MAX>(dst, ModuleName::Directory)" not in body \
            or "GetModuleFileNameW(" not in module or "utf8(wide, dst, N)" not in module \
            or "WideCharToMultiByte(CP_UTF8," not in encode:
        f.append("%s: Sys_GetExeDir is not GetModuleFileNameW + CP_UTF8" % HELPER)
    for m in ANSI_FILE_APIS.finditer(win):
        f.append("%s: ANSI %s(, use the W form" % (HELPER, m.group(1)))

    # 5. the stragglers
    body = c_block(strip_rs(src.get(DEBUGLOG, "")), "fn LOG_Init(")
    if body is None or "Sys_open(path.as_ptr().cast()," not in body or re.search(r"\b_?open\s*\(", body):
        f.append("%s: qconsole.log is not opened through Sys_open" % DEBUGLOG)
    body = c_block(strip_c(src.get(MENU, "")), "static void M_Maps_OpenSkill (")
    if body is None or "Sys_FileMTime (info, &mtime)" not in body or re.search(r"(?<![\w])stat\s*\(", body):
        f.append("%s: the resume check does not use Sys_FileMTime" % MENU)
    if re.search(r"(?<![\w])stat\s*\(", strip_rs(src.get(SOUNDFONT, ""))):
        f.append("%s: stat( takes the ANSI codepage on Windows" % SOUNDFONT)
    t = strip_rs(src.get(TIMIDITY, ""))
    for call, arg in (("mid_init", "path.as_ptr().cast()"), ("mid_set_soundfont", "sf2")):
        native = r"let\s+native\s*=\s*Sys_NativePath\(\s*" + re.escape(arg) + r",[^;]*;"
        if not re.search(native + r"[^{}]*?\b" + call + r"\(native\)", t):
            f.append("%s: %s does not pass a native path to libTiMidity" % (TIMIDITY, call))

    # 6. the harnesses that compile the C originals
    for path in HARNESSES:
        if "FILE *Sys_fopen(const char *path, const char *mode)" not in src.get(path, ""):
            f.append("%s: no Sys_fopen stub, the C original will not link" % path)
    return f


def sub(src, path, old, new, count=1):
    if src[path].count(old) < 1:
        raise SystemExit("FAIL: mutation anchor not found in %s: %r" % (path, old))
    out = dict(src)
    out[path] = src[path].replace(old, new, count)
    return out


def add(src, path, text):
    out = dict(src)
    out[path] = text
    return out


MUTANTS = [
    ("save files bypass Sys_fopen", lambda s: sub(s, "engine/rust/src/host_save.rs", "Sys_fopen(", "fopen(")),
    ("bare fopen in image.c", lambda s: sub(s, "engine/h2shared/image.c", "Sys_fopen(", "fopen(")),
    ("Unix file copies bypass Sys_fopen",
     lambda s: sub(s, "engine/rust/src/sys_unix.rs", "Sys_fopen(", "fopen(")),
    # hwsv's operator log files, sv_ccmds.c's until #1171
    ("sv_ccmds_hw.rs opens its logs with the ANSI fopen",
     lambda s: sub(s, "engine/rust/src/sv_ccmds_hw.rs", "Sys_fopen(", "fopen(")),
    ("new vendored-looking header calls fopen",
     lambda s: add(s, "engine/h2shared/newlib.h", "static FILE *x(void) { return fopen(\"a\", \"r\"); }\n")),
    ("Windows fs_fopen links to the ANSI CRT",
     lambda s: sub(s, ABI, "self::Sys_fopen as fs_fopen", "self::fopen as fs_fopen")),
    ("non-Windows fs_fopen requires an engine symbol",
     lambda s: sub(s, ABI, "self::fopen as fs_fopen", "self::Sys_fopen as fs_fopen")),
    ("Sys_fopen recurses on ANSI fallback",
     lambda s: sub(s, HELPER, "|| fopen(path, mode)", "|| Sys_fopen(path, mode)")),
    ("cmd.rs imports the ANSI CRT under the shared name",
     lambda s: sub(s, "engine/rust/src/cmd.rs", "fs_fopen,", "fopen as fs_fopen,")),
    ("quakefs.rs grows its own _wfopen",
     lambda s: sub(s, "engine/rust/src/quakefs.rs", "fs_fopen(", "_wfopen(")),
    ("Sys_fopen calls the ANSI fopen on Windows",
     lambda s: sub(s, HELPER, "_wfopen(wpath, wmode)", "fopen(path, mode)")),
    ("Sys_FileMTime stats the ANSI path on Windows",
     lambda s: sub(s, HELPER, "_wstat64(wpath, p)", "_stat64(path, p)")),
    ("Sys_open opens the ANSI path on Windows",
     lambda s: sub(s, HELPER, "_wopen(wpath, flags, mode)", "open(path, flags, mode)")),
    ("UTF-8 decoding is lenient",
     lambda s: sub(s, WIN_PATH, "MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,",
                   "MultiByteToWideChar(CP_UTF8, 0,")),
    ("sys.h loses Sys_fopen",
     lambda s: sub(s, SYS_H, "FILE *Sys_fopen (const char *path, const char *mode);\n", "")),
    ("hwsv does not compile sys_files",
     lambda s: sub(s, CMAKE, "set(RUST_ENGINE_HWSV_FEATURES ${RUST_ENGINE_COMMON_FEATURES}",
                   "set(RUST_ENGINE_HWSV_FEATURES")),
    ("hwsv Sys_FileType is ANSI",
     lambda s: add(s, SYS_WIN[0], s[SYS_WIN[0]] + "\nfn attrs() { GetFileAttributes(path); }\n")),
    ("h2ded find record is ANSI",
     lambda s: add(s, SYS_WIN[1], s[SYS_WIN[1]] + "\nWIN32_FIND_DATA data;\n")),
    ("exe dir is ANSI",
     lambda s: sub(s, WIN_PATH, "GetModuleFileNameW(null_mut(), wide,", "GetModuleFileName(null_mut(), dst,")),
    ("qconsole.log opened with the ANSI open",
     lambda s: sub(s, DEBUGLOG, "Sys_open(path.as_ptr().cast(),", "open(path.as_ptr().cast(),")),
    ("Maps menu stats the ANSI path",
     lambda s: sub(s, MENU, "Sys_FileMTime (info, &mtime) == 0", "stat (info, &mtime) == 0")),
    ("SF_FileExists stats the ANSI path",
     lambda s: sub(s, SOUNDFONT, "Sys_FileType(path) == FS_ENT_FILE", "stat(path, &mut st) == 0")),
    ("libTiMidity gets the UTF-8 timidity.cfg path",
     lambda s: sub(s, TIMIDITY, "mid_init(native)", "mid_init(path.as_ptr().cast())")),
    ("libTiMidity gets the UTF-8 soundfont path",
     lambda s: sub(s, TIMIDITY, "mid_set_soundfont(native)", "mid_set_soundfont(sf2)")),
    ("quakefs harness loses its Sys_fopen stub",
     lambda s: sub(s, HARNESSES[1], "FILE *Sys_fopen(const char *path, const char *mode)",
                   "FILE *Sys_fopen_unused(const char *path, const char *mode)")),
]

# Must still pass: the scan reads code, not prose or string contents.
CONTROLS = [
    ("fopen( in a comment and a string",
     lambda s: sub(s, "engine/hexen2/host.c", "#include \"quakedef.h\"",
                   "#include \"quakedef.h\"\n/* fopen(x) */ // fopen(y)\nstatic const char *dummy_s = \"fopen(z)\";")),
    ("fopen( in a host-side test",
     lambda s: add(s, "engine/tests/new_test.c", "int main(void){ return fopen(\"a\",\"r\") != 0; }\n")),
]


def main():
    src = load()
    errors = check(src)
    if errors:
        sys.exit("FAIL:\n  " + "\n  ".join(errors))
    blind = [name for name, mut in MUTANTS if not check(mut(src))]
    if blind:
        sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    bad = [(name, check(ctl(src))) for name, ctl in CONTROLS]
    bad = [(n, e) for n, e in bad if e]
    if bad:
        sys.exit("FAIL: controls rejected:\n  " + "\n  ".join("%s: %s" % (n, e[0]) for n, e in bad))
    print("PASS engine opens files through Sys_fopen and UTF-8 W paths (%d mutants caught, %d controls pass)"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
