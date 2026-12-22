#!/usr/bin/env python3
"""Every file the engine opens goes through one UTF-8 path helper (#647).

On Windows the engine's paths are UTF-8: Sys_GetBasedir (the three
sys_win.c) and Sys_GetExeDir (h2shared/sys_exedir.c) build them from
GetCurrentDirectoryW / GetModuleFileNameW, and the Sys_* file calls decode
them with CP_UTF8 for the W APIs.  The C runtime's fopen, open and stat read
their path in the ANSI codepage instead, so one of them left on a path under
a non-ASCII install directory fails, or opens some other file.  This pins:

  - no bare fopen( in engine C outside sys_fopen.c, the helper, and a named
    list of vendored headers (stb_image_write is pinned by
    test_stbiw_utf8.py; the others' file-open entry points are unused);
  - the Rust archive's fopen externs link to Sys_fopen on Windows, and
    nothing there calls _wfopen itself;
  - sys_fopen.c's Windows half calls _wfopen / _wopen / _wstat64 on a CP_UTF8
    conversion, the helpers are declared in sys.h, and the file is compiled
    into the Hexen II targets and hwsv;
  - Sys_GetBasedir in all three sys_win.c and Sys_GetExeDir use the W calls
    and CP_UTF8, no sys_win.c calls an ANSI-macro file API, and each one's
    Sys_UTF8ToWideBuf reads strict UTF-8, then the ANSI codepage (a path
    from the ANSI command line or environment);
  - the open/stat/third-party stragglers: qconsole.log (debuglog.c), the Maps
    menu's resume stat (menu.c), SF_FileExists (soundfont.c), and the paths
    handed to libTiMidity, which opens with the ANSI fopen (snd_timidity.c);
  - the differential harnesses that compile cmd.c and quakefs.c define the
    Sys_fopen those now call.

Every run also applies a list of mutations to the sources in memory and
requires each to be caught, plus controls that must still pass, so a check
that has gone blind fails here.  Stock python3, no compiler; extended.yml.

  python3 tools/test_sys_fopen_utf8.py
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]

HELPER = "engine/h2shared/sys_fopen.c"
SYS_H = "engine/h2shared/sys.h"
CMAKE = "engine/CMakeLists.txt"
EXEDIR = "engine/h2shared/sys_exedir.c"
SYS_WIN = (
    "engine/hexen2/sys_win.c",
    "engine/hexen2/server/sys_win.c",
    "engine/hexenworld/server/sys_win.c",
)
DEBUGLOG = "engine/h2shared/debuglog.c"
MENU = "engine/hexen2/menu.c"
SOUNDFONT = "engine/h2shared/soundfont.c"
TIMIDITY = "engine/h2shared/snd_timidity.c"
HARNESSES = (
    "engine/rust/cmd/tests/diff_harness.c",
    "engine/rust/quakefs/tests/diff_harness.c",
)
# Vendored single-header libraries, by name: a new one that calls fopen must
# be looked at, not waved through by a pattern.
VENDORED = {
    "engine/h2shared/stb_image.h",
    "engine/h2shared/stb_image_write.h",
    "engine/h2shared/dr_wav.h",
    "engine/h2shared/dr_mp3.h",
    "engine/h2shared/dr_flac.h",
}
# Host-side test programs: they run on Linux CI, never ship.
TEST_DIRS = re.compile(r"^engine/(tests|rust/[^/]+/tests)/")

ANSI_FILE_APIS = re.compile(
    r"\b(GetCurrentDirectory|GetModuleFileName|CreateDirectory|RemoveDirectory|"
    r"DeleteFile|MoveFile|MoveFileEx|GetFileAttributes|CopyFile|FindFirstFile|"
    r"FindNextFile)\s*\(")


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
        if not path.endswith((".c", ".h")) or path == HELPER or path in VENDORED:
            continue
        if TEST_DIRS.match(path):
            continue
        for m in re.finditer(r"(?<![\w])fopen\s*\(", strip_c(text)):
            line = strip_c(text).count("\n", 0, m.start()) + 1
            f.append("%s:%d: bare fopen(, use Sys_fopen" % (path, line))

    # 2. the Rust archive: fopen externs resolve to Sys_fopen on Windows
    for path, text in src.items():
        if not (path.startswith("engine/rust/src/") and path.endswith(".rs")):
            continue
        t = strip_rs(text)
        for m in re.finditer(r"\bfn fopen\s*\(", t):
            before = t[:m.start()].rstrip().splitlines()[-1].strip()
            if before != '#[cfg_attr(windows, link_name = "Sys_fopen")]':
                f.append("%s: extern fn fopen is not #[cfg_attr(windows, link_name = \"Sys_fopen\")]" % path)
        if re.search(r"\b_wfopen\b", t):
            f.append("%s: calls _wfopen itself instead of Sys_fopen" % path)

    # 3. the helper
    helper = strip_c(src.get(HELPER, ""))
    # the second PLATFORM_WINDOWS block; the first is the includes
    i, j = helper.rfind("#if defined(PLATFORM_WINDOWS)"), helper.rfind("#else")
    win = helper[i:j] if 0 <= i < j and helper.count("#if defined(PLATFORM_WINDOWS)") == 2 else ""
    if not win:
        f.append("%s: no PLATFORM_WINDOWS half" % HELPER)
    else:
        widen = c_block(win, "static widen_t Sys_Widen (") or ""
        calls = re.findall(r"MultiByteToWideChar\(CP_UTF8, (\w+),", widen)
        if len(calls) != 2 or set(calls) != {"MB_ERR_INVALID_CHARS"}:
            f.append("%s: Sys_Widen does not size and decode paths as strict UTF-8" % HELPER)
        for fn, call in (("FILE *Sys_fopen (", "_wfopen ("), ("int Sys_open (", "_wopen ("),
                         ("int Sys_FileMTime (", "_wstat64 (")):
            body = c_block(win, fn)
            if body is None:
                f.append("%s: Windows %s...) missing" % (HELPER, fn))
            elif call + "wpath" not in body or "Sys_Widen(path" not in body:
                f.append("%s: Windows %s...) does not call %s...) on the UTF-16 path" % (HELPER, fn, call))
        body = c_block(win, "const char *Sys_NativePath (")
        if body is None or "WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS" not in win \
                or "GetShortPathNameW" not in body:
            f.append("%s: Sys_NativePath does not convert to the ANSI codepage / 8.3 name" % HELPER)
    hdr = strip_c(src.get(SYS_H, ""))
    for decl in ("FILE *Sys_fopen (const char *path, const char *mode);",
                 "int Sys_open (const char *path, int flags, int mode);",
                 "int Sys_FileMTime (const char *path, time_t *mtime);",
                 "const char *Sys_NativePath (const char *path, char *buf, size_t bufsize);"):
        if decl not in hdr:
            f.append("%s: missing %s" % (SYS_H, decl))
    cm = src.get(CMAKE, "")
    for name in ("COMMON_SOURCES", "HWSV_SOURCES"):
        m = re.search(r"set\(%s\b(.*?)\n\s*\)" % name, cm, flags=re.S)
        if not m or "${COMMONDIR}/sys_fopen.c" not in re.sub(r"#[^\n]*", "", m.group(1)):
            f.append("%s: sys_fopen.c is not in %s" % (CMAKE, name))

    # 4. the W calls that make the paths UTF-8 in the first place
    for path in SYS_WIN:
        t = strip_c(src.get(path, ""))
        body = c_block(t, "static int Sys_GetBasedir (")
        if body is None:
            f.append("%s: no Sys_GetBasedir" % path)
            continue
        w, a = body.find("GetCurrentDirectoryW("), body.find("GetCurrentDirectoryA(")
        if w < 0 or "WideCharToMultiByte(CP_UTF8," not in body:
            f.append("%s: Sys_GetBasedir is not GetCurrentDirectoryW + CP_UTF8" % path)
        elif a >= 0 and a < w:
            f.append("%s: Sys_GetBasedir tries the ANSI form first" % path)
        for m in ANSI_FILE_APIS.finditer(t):
            f.append("%s: ANSI %s( takes a UTF-8 path, use the W form" % (path, m.group(1)))
        conv = c_block(t, "static wchar_t *Sys_UTF8ToWideBuf (") or ""
        u, a = conv.find("MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,"), conv.find("MultiByteToWideChar(CP_ACP,")
        if u < 0 or a < u:
            f.append("%s: Sys_UTF8ToWideBuf is not strict UTF-8 first, then the ANSI codepage" % path)
        if re.search(r"\bWIN32_FIND_DATA\b", t):
            f.append("%s: WIN32_FIND_DATA is the ANSI find record" % path)
    t = strip_c(src.get(EXEDIR, ""))
    body = c_block(t, "const char *Sys_GetExeDir (")
    if body is None or "GetModuleFileNameW(" not in body or "WideCharToMultiByte(CP_UTF8," not in body:
        f.append("%s: Sys_GetExeDir is not GetModuleFileNameW + CP_UTF8" % EXEDIR)
    for m in ANSI_FILE_APIS.finditer(t):
        f.append("%s: ANSI %s(, use the W form" % (EXEDIR, m.group(1)))

    # 5. the stragglers
    body = c_block(strip_c(src.get(DEBUGLOG, "")), "void LOG_Init (")
    if body is None or "Sys_open (logfilename," not in body or re.search(r"(?<![\w])open\s*\(", body):
        f.append("%s: qconsole.log is not opened through Sys_open" % DEBUGLOG)
    body = c_block(strip_c(src.get(MENU, "")), "static void M_Maps_OpenSkill (")
    if body is None or "Sys_FileMTime (info, &mtime)" not in body or re.search(r"(?<![\w])stat\s*\(", body):
        f.append("%s: the resume check does not use Sys_FileMTime" % MENU)
    if re.search(r"(?<![\w])stat\s*\(", strip_c(src.get(SOUNDFONT, ""))):
        f.append("%s: stat( takes the ANSI codepage on Windows" % SOUNDFONT)
    t = strip_c(src.get(TIMIDITY, ""))
    for m in re.finditer(r"\b(mid_init|mid_set_soundfont)\s*\(\s*(\w+)\s*\)", t):
        if m.group(2) not in ("native", "timi_env", "NULL"):
            f.append("%s: %s(%s) hands libTiMidity's ANSI fopen a UTF-8 path; pass Sys_NativePath's"
                     % (TIMIDITY, m.group(1), m.group(2)))
    if t.count("Sys_NativePath(") < 2:
        f.append("%s: the soundfont and timidity.cfg paths are not both converted" % TIMIDITY)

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
    ("bare fopen in host_save.h", lambda s: sub(s, "engine/hexen2/host_save.h", "Sys_fopen (", "fopen (")),
    ("bare fopen in image.c", lambda s: sub(s, "engine/h2shared/image.c", "Sys_fopen(", "fopen(")),
    ("bare fopen in hwsv's sys_unix.c", lambda s: sub(s, "engine/hexenworld/server/sys_unix.c", "Sys_fopen (", "fopen (")),
    # hwsv's operator log files, sv_ccmds.c's until #1171
    ("sv_ccmds_hw.rs opens its logs with the ANSI fopen",
     lambda s: sub(s, "engine/rust/src/sv_ccmds_hw.rs", "    fn Sys_fopen(", "    fn fopen(")),
    ("new vendored-looking header calls fopen",
     lambda s: add(s, "engine/h2shared/newlib.h", "static FILE *x(void) { return fopen(\"a\", \"r\"); }\n")),
    ("cmd.rs fopen links to the ANSI CRT",
     lambda s: sub(s, "engine/rust/src/cmd.rs", '#[cfg_attr(windows, link_name = "Sys_fopen")]\n', "")),
    ("quakefs.rs fopen links to the ANSI CRT",
     lambda s: sub(s, "engine/rust/src/quakefs.rs", '#[cfg_attr(windows, link_name = "Sys_fopen")]\n', "")),
    ("quakefs.rs grows its own _wfopen",
     lambda s: sub(s, "engine/rust/src/quakefs.rs", "    fopen(path, mode)\n}",
                   "    _wfopen(path, mode)\n}")),
    ("Sys_fopen calls the ANSI fopen on Windows",
     lambda s: sub(s, HELPER, "f = _wfopen (wpath, modebuf);", "f = fopen (path, mode);")),
    ("Sys_FileMTime stats the ANSI path on Windows",
     lambda s: sub(s, HELPER, "rc = _wstat64 (wpath, &st);", "rc = _stat64 (path, &st);")),
    ("Sys_open opens the ANSI path on Windows",
     lambda s: sub(s, HELPER, "fd = _wopen (wpath, flags, mode);", "fd = _open (path, flags, mode);")),
    ("UTF-8 decoding is lenient",
     lambda s: sub(s, HELPER, "MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0)",
                   "MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0)")),
    ("sys.h loses Sys_fopen",
     lambda s: sub(s, SYS_H, "FILE *Sys_fopen (const char *path, const char *mode);\n", "")),
    ("hwsv does not compile sys_fopen.c",
     lambda s: sub(s, CMAKE, "        ${COMMONDIR}/sys_fopen.c\n", "")),
    ("client basedir is ANSI",
     lambda s: sub(s, SYS_WIN[0], "GetCurrentDirectoryW(", "GetCurrentDirectory(", 2)),
    ("h2ded basedir converted to the ANSI codepage",
     lambda s: sub(s, SYS_WIN[1], "WideCharToMultiByte(CP_UTF8, 0, wide, -1, dst,",
                   "WideCharToMultiByte(CP_ACP, 0, wide, -1, dst,")),
    ("hwsv basedir tries ANSI first",
     lambda s: sub(s, SYS_WIN[2], "widelen = GetCurrentDirectoryW(0, NULL);",
                   "GetCurrentDirectoryA(0, NULL); widelen = GetCurrentDirectoryW(0, NULL);")),
    ("client path conversion is lenient UTF-8",
     lambda s: sub(s, SYS_WIN[0], "MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8path,",
                   "MultiByteToWideChar(CP_UTF8, 0, utf8path,")),
    ("hwsv path conversion has no ANSI-codepage fallback",
     lambda s: sub(s, SYS_WIN[2], "MultiByteToWideChar(CP_ACP, 0, utf8path, -1, buf, buflen) != 0",
                   "0")),
    ("hwsv Sys_FileType is ANSI",
     lambda s: sub(s, SYS_WIN[2], "GetFileAttributesW(widepath)", "GetFileAttributes(path)")),
    ("h2ded find record is ANSI",
     lambda s: sub(s, SYS_WIN[1], "	WIN32_FIND_DATAW	data;\n} winfind_t;", "	WIN32_FIND_DATA		data;\n} winfind_t;")),
    ("exe dir is ANSI",
     lambda s: sub(s, EXEDIR, "GetModuleFileNameW(NULL, wide, MAX_OSPATH)", "GetModuleFileName(NULL, exedir, MAX_OSPATH)")),
    ("qconsole.log opened with the ANSI open",
     lambda s: sub(s, DEBUGLOG, "Sys_open (logfilename,", "open (logfilename,")),
    ("Maps menu stats the ANSI path",
     lambda s: sub(s, MENU, "Sys_FileMTime (info, &mtime) == 0", "stat (info, &mtime) == 0")),
    ("SF_FileExists stats the ANSI path",
     lambda s: sub(s, SOUNDFONT, "return Sys_FileType(path) == FS_ENT_FILE;",
                   "struct stat st; return stat(path, &st) == 0;")),
    ("libTiMidity gets the UTF-8 timidity.cfg path",
     lambda s: sub(s, TIMIDITY, "return mid_init(native);", "return mid_init(path);")),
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
