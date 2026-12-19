#!/usr/bin/env python3
"""The 2021 Quake rerelease's `$' strings print their text in the Quake VM (#1291).

The rerelease's progs.dat prints keys such as "$qc_need_gold_key", with {}
and {N} placeholders for the arguments after them.  The text is in
localization/loc_<language>.txt inside QuakeEX.kpf, a zip beside the
rerelease's id1.  engine/h2shared/loc_core.c ports Ironwail's parser,
lookup, formatter and UTF-8 transliteration (d5979e28, Quake/common.c);
localization.c loads it for whatever Quake PAK is mounted; pr_cmds.c's
PF_QuakeVarString and PF_WriteString use it for Quake's progs alone.

No rerelease data is on the dev box and none may be committed, so this
writes a synthetic QuakeEX.kpf (a deflated zip, as the rerelease's is) with
an English and a French loc file and checks:

  - loc_core.c, compiled with miniz.c, reads the entry out of the zip, parses
    it as Ironwail does (comments, a BOM, quotes, escapes, whitespace, a
    line with no `='), looks keys up by "$name" only, survives 600 keys'
    worth of hash collisions, transliterates UTF-8 to Quake's characters,
    and formats {} / {N};
  - PF_QuakeVarString and PF_QuakeStringArg, compiled from pr_cmds.c against
    stubs, concatenate plain arguments, format a localised one, and leave a
    string with no table untouched (an original id1's progs is unchanged);
  - the glue is wired: Quake's progs alone take that path, WriteString is
    localised, LOC_Init runs from both Host_InitLocals (client and h2ded), the table follows
    FS_QuakeGeneration, QuakeEX.kpf is looked for above the pak0's folder
    then in it, English is the fallback, and both new files are built.

Every check is run against mutants too, and each must be caught.  Live
verification with the rerelease's own QuakeEX.kpf is still owed (#1291).
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
H2S = ROOT / "engine/h2shared"
CORE = H2S / "loc_core.c"
GLUE = H2S / "localization.c"
PR_CMDS = H2S / "pr_cmds.c"
HOST = ROOT / "engine/hexen2/host.c"
SV_HOST = ROOT / "engine/hexen2/server/host.c"
CMAKE = ROOT / "engine/CMakeLists.txt"
QUAKEFS_RS = ROOT / "engine/rust/src/quakefs.rs"

ENGLISH = (
    "\ufeffqc_gold_key = \"You need the gold key\"\n"
    "// synthetic loc_english.txt for test_quake_localization.py\n"
    "   qc_spaced   =   \"  kept inside quotes  \"  \n"
    "qc_escapes = \"line\\none \\\"quoted\\\" tab\\tend\"\n"
    "qc_unquoted = plain value   \n"
    "qc_after_unquoted = \"café\"\n"
    "qc_format = \"{} picked up {1} and {0}\"\n"
    "qc_bullet = \"• dot\"\n"
    "qc_cyrillic = \"Ж\"\n"
    "qc_equals = \"a = b\"\n"
    "this line has no equals sign\n"
    "/ malformed comment\n"
    "qc_last = \"no newline at the end\""
)
FRENCH = "qc_gold_key = \"Il vous faut la clé d'or\"\n"

CORE_MAIN = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "loc_core.h"
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf ("FAIL: %s\n", m); fails++; } } while (0)
#define IS(key, want) do { const char *v = LOC_LookupRaw (key); \
	if (!v || strcmp (v, want)) { printf ("FAIL: %s = [%s], want [%s]\n", key, v ? v : "(null)", want); fails++; } } while (0)
static const char *args[] = { "Ranger", "the axe" };
static const char *arg (int i, void *u) { (void) u; return i >= 0 && i < 2 ? args[i] : "?"; }
static char *zip (const char *path, const char *name)
{
	FILE *f = fopen (path, "rb");
	char *text = LOC_ReadZipEntry (f, name);
	if (f)
		fclose (f);
	return text;
}
int main (int argc, char **argv)
{
	char *text, out[64], big[64];
	int i, n;
	(void) argc;

	CHECK (!LOC_HasPlaceholdersIn ("{}"), "placeholders with no table loaded");
	CHECK (!LOC_LookupRaw ("$qc_gold_key"), "a lookup with no table loaded");
	CHECK (!strcmp (LOC_Lookup ("$qc_gold_key"), "$qc_gold_key"), "no table: the key itself");

	CHECK (!zip (argv[1], "localization/loc_klingon.txt"), "a missing zip entry");
	CHECK (!zip (argv[2], "localization/loc_english.txt"), "a file that is not a zip");
	CHECK (!LOC_ReadZipEntry (NULL, "x"), "no file");
	text = zip (argv[1], "localization/loc_english.txt");
	CHECK (text != NULL, "loc_english.txt out of QuakeEX.kpf");
	if (!text)
		return 1;
	n = LOC_ParseText (text);
	CHECK (n == 10, "ten entries (comments and a line with no `=' skipped)");
	if (n != 10)
		printf ("  got %d\n", n);
	IS ("$qc_gold_key", "You need the gold key");
	IS ("$qc_spaced", "  kept inside quotes  ");
	IS ("$qc_escapes", "line\none \"quoted\" tab\tend");
	IS ("$qc_unquoted", "plain value");
	IS ("$qc_after_unquoted", "cafe");
	IS ("$qc_format", "{} picked up {1} and {0}");
	IS ("$qc_bullet", "\x85 dot");	/* the lowest qchar drawn as U+2022 */
	IS ("$qc_cyrillic", "Zh");
	IS ("$qc_equals", "a = b");
	IS ("$qc_last", "no newline at the end");
	CHECK (!LOC_LookupRaw ("qc_gold_key"), "a key without `$' is not looked up");
	CHECK (!LOC_LookupRaw ("$qc_missing"), "a missing key");
	CHECK (!LOC_LookupRaw ("$"), "a bare `$'");
	CHECK (!strcmp (LOC_Lookup ("$qc_missing"), "$qc_missing"), "a missing key falls back to itself");
	CHECK (!strcmp (LOC_Lookup ("plain"), "plain"), "a plain string passes through");

	CHECK (LOC_HasPlaceholdersIn ("a {} b"), "{} is a placeholder");
	CHECK (LOC_HasPlaceholdersIn ("{12}"), "{12} is a placeholder");
	CHECK (!LOC_HasPlaceholdersIn ("{x} { } {"), "{x}, { } and { are not");
	LOC_FormatWith (LOC_Lookup ("$qc_format"), arg, NULL, out, sizeof(out));
	CHECK (!strcmp (out, "Ranger picked up the axe and Ranger"), "{} and {N} take their arguments");
	LOC_FormatWith ("{5}!", arg, NULL, out, sizeof(out));
	CHECK (!strcmp (out, "?!"), "an index past the arguments takes getarg's answer");
	n = (int) LOC_FormatWith ("0123456789{0}", arg, NULL, big, 14);
	CHECK (n == 13 && !strcmp (big, "0123456789Ran"), "the output is cut at its size and terminated");

	/* six hundred keys: every one found through the collisions */
	text = malloc (600 * 32);
	text[0] = 0;
	for (i = 0; i < 600; i++)
		sprintf (text + strlen (text), "k%d = \"v%d\"\n", i, i * 7);
	CHECK (LOC_ParseText (text) == 600, "600 entries");
	for (i = 0; i < 600; i++)
	{
		char key[16], want[16];
		const char *v;
		sprintf (key, "$k%d", i);
		sprintf (want, "v%d", i * 7);
		v = LOC_LookupRaw (key);
		if (!v || strcmp (v, want))
		{
			printf ("FAIL: %s after 600 keys\n", key);
			fails++;
			break;
		}
	}
	CHECK (!LOC_LookupRaw ("$qc_gold_key"), "a new file replaces the old table");

	text = zip (argv[1], "localization/loc_french.txt");
	CHECK (text && LOC_ParseText (text) == 1, "loc_french.txt");
	IS ("$qc_gold_key", "Il vous faut la cle d'or");

	text = malloc (32);
	strcpy (text, "// nothing\n\n");
	CHECK (LOC_ParseText (text) == 0, "a file of comments loads nothing");
	CHECK (!LOC_LookupRaw ("$qc_gold_key") && !LOC_HasPlaceholdersIn ("{}"), "and leaves the table empty");
	LOC_ParseText (NULL);
	return fails != 0;
}
"""

VARSTRING_MAIN = r"""
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "loc_core.h"
typedef int qboolean;
#define true 1
#define false 0
#define OFS_PARM0 4
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf ("FAIL: %s\n", m); fails++; } } while (0)
static int pr_argc;
static const char *parms[8];
#define G_STRING(o) (parms[((o) - OFS_PARM0) / 3])
static void Con_Printf (const char *f, ...) { (void) f; }
static void Con_DPrintf (const char *f, ...) { (void) f; }
static size_t q_strlcat (char *d, const char *s, size_t n)
{
	size_t l = strlen (d), m = strlen (s);
	if (l + m < n) memcpy (d + l, s, m + 1);
	else if (l < n) { memcpy (d + l, s, n - l - 1); d[n - 1] = 0; }
	return l + m;
}
static const char *LOC_GetString (const char *k) { return LOC_Lookup (k); }
static qboolean LOC_HasPlaceholders (const char *s) { return LOC_HasPlaceholdersIn (s); }
#define LOC_Format LOC_FormatWith
@ARG@
@VAR@
static const char *call (int first, int n, const char *a, const char *b, const char *c)
{
	parms[0] = a; parms[1] = b; parms[2] = c;
	pr_argc = n;
	return PF_QuakeVarString (first);
}
int main (void)
{
	char *text = malloc (256);
	CHECK (!strcmp (call (0, 2, "$qc_got", " x", ""), "$qc_got x"), "no table: Quake 1.06's concatenation");
	CHECK (!strcmp (call (0, 2, "{} y", "z", ""), "{} y" "z"), "no table: a brace is text");
	strcpy (text, "qc_got = \"You got {}\"\nqc_axe = \"the Axe\"\nqc_hi = \"Hello\"\n");
	LOC_ParseText (text);
	CHECK (!strcmp (call (0, 2, "$qc_got", "$qc_axe", ""), "You got the Axe"),
	       "a localised format takes localised arguments");
	CHECK (!strcmp (call (1, 3, "ent", "$qc_got", "$qc_axe"), "You got the Axe"),
	       "sprint/centerprint: the format is the second argument");
	CHECK (!strcmp (call (0, 3, "$qc_hi", ", ", "$qc_axe"), "Hello, the Axe"),
	       "no placeholder: every argument localised and joined");
	CHECK (!strcmp (call (0, 1, "{}", "", ""), ""), "a placeholder past the arguments is empty");
	CHECK (!strcmp (call (2, 2, "a", "b", ""), ""), "first past argc is empty");
	return fails != 0;
}
"""


def function(text, signature):
    start = re.search(re.escape(signature) + r"[^{;]*\{", text).start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def compile_run(cc, td, name, sources, args=()):
    exe = Path(td) / name
    r = subprocess.run([cc, "-std=gnu99", "-O1", "-w", "-I", str(H2S), "-o", str(exe)] + sources,
                       capture_output=True, text=True)
    if r.returncode:
        return "%s: compile failed:\n%s%s" % (name, r.stdout, r.stderr[-3000:])
    r = subprocess.run([str(exe)] + list(args), capture_output=True)
    out = r.stdout.decode("latin-1")
    return (out or "%s failed" % name) if r.returncode else None


def run_core(cc, src, td):
    core = Path(td) / "loc_core.c"
    core.write_text(src["core"])
    main = Path(td) / "core_main.c"
    main.write_text(CORE_MAIN)
    return compile_run(cc, td, "core", [str(main), str(core), str(H2S / "miniz.c")],
                       [str(Path(td) / "QuakeEX.kpf"), str(Path(td) / "notazip.kpf")])


def run_varstring(cc, src, td):
    try:
        arg = function(src["pr"], "static const char *PF_QuakeStringArg (int idx, void *userdata)")
        var = function(src["pr"], "static char *PF_QuakeVarString (int first)")
    except (AttributeError, ValueError):
        return "PF_QuakeStringArg / PF_QuakeVarString not found in pr_cmds.c"
    core = Path(td) / "loc_core.c"
    core.write_text(src["core"])
    main = Path(td) / "var_main.c"
    main.write_text("#include <stdlib.h>\n" + VARSTRING_MAIN.replace("@ARG@", arg).replace("@VAR@", var))
    return compile_run(cc, td, "var", [str(main), str(core), str(H2S / "miniz.c")])


def source_checks(src):
    errs = []
    pr, glue, host, cmake, rs = src["pr"], src["glue"], src["host"], src["cmake"], src["rs"]
    try:
        var = function(pr, "static char *PF_VarString (int\tfirst)")
        if not re.search(r"#ifndef H2W\s*if \(PF_QuakeProgs \(\)\)\s*return PF_QuakeVarString \(first\);\s*#endif",
                         var):
            errs.append("PF_VarString does not hand Quake's progs to PF_QuakeVarString")
        if "LOC_" in var:
            errs.append("Hexen II's PF_VarString localises")
        ws = function(pr, "static void PF_WriteString (void)")
        if not re.search(r"if \(PF_QuakeProgs \(\)\)\s*\{\s*MSG_WriteString \(WriteDest\(\), "
                         r"LOC_GetString \(G_STRING\(OFS_PARM1\)\)\);\s*return;", ws):
            errs.append("WriteString from Quake's progs is not localised")
    except (AttributeError, ValueError) as e:
        errs.append("pr_cmds.c: %s" % e)
    if not re.search(r"Host_InitCommands \(\);\s*LOC_Init \(\);", host):
        errs.append("LOC_Init does not run from Host_InitLocal")
    if not re.search(r"Host_InitCommands \(\);\s*LOC_Init \(\);", src["svhost"]):
        errs.append("LOC_Init does not run from h2ded's Host_InitLocal (hexen2/server/host.c)")
    try:
        refresh = function(glue, "static void LOC_Refresh (void)")
        if "loc_generation == FS_QuakeGeneration ()" not in refresh or \
                "loc_generation = FS_QuakeGeneration ();" not in refresh:
            errs.append("the table does not follow the Quake mount")
        if "LOC_ParseText (NULL);" not in refresh or \
                refresh.index("LOC_ParseText (NULL);") > refresh.index("FS_QuakeMode () == FS_QUAKE_NONE"):
            errs.append("leaving a Quake mode keeps the old table")
        if not re.search(r'if \(!LOC_LoadFile \(va\("localization/loc_%s\.txt", userlang\)\)\)\s*'
                         r'LOC_LoadFile \("localization/loc_english\.txt"\);', refresh):
            errs.append("loc_english.txt is not the fallback")
        load = function(glue, "static qboolean LOC_LoadFile (const char *file)")
        if load.index("FS_LoadMallocFile (file, NULL)") > load.index("LOC_ReadKpf (file)"):
            errs.append("QuakeEX.kpf is read before the search path")
        kpf = function(glue, "static char *LOC_ReadKpf (const char *file)")
        if "for (up = 1; up >= 0; up--)" not in kpf or '"%s/QuakeEX.kpf"' not in kpf or \
                'Sys_fopen (path, "rb")' not in kpf:
            errs.append("QuakeEX.kpf is not looked for above id1, then in it")
        lang = function(glue, "static void LOC_Language_f (cvar_t *var)")
        if "loc_stale = true;" not in lang:
            errs.append("a language change does not reload")
        if 'static cvar_t\tquake_language = {"quake_language", "auto", CVAR_ARCHIVE};' not in glue:
            errs.append("quake_language is not Ironwail's language (auto, archived)")
        if '"language"' in glue:
            errs.append("localization.c registers Hexen II's `language' (cl_string.c, #919)")
        get = function(glue, "const char *LOC_GetString (const char *key)")
        if "LOC_Refresh ();" not in get:
            errs.append("LOC_GetString reads a stale table")
    except (AttributeError, ValueError) as e:
        errs.append("localization.c: %s" % e)
    for f in ("loc_core.c", "localization.c"):
        if "${COMMONDIR}/%s" % f not in cmake:
            errs.append("%s is not built" % f)
    if 'pub unsafe extern "C" fn FS_QuakePak() -> *const c_char {' not in rs:
        errs.append("quakefs.rs does not export FS_QuakePak")
    return errs


def check(cc, src, td):
    errs = source_checks(src)
    if errs:
        return "\n".join(errs)
    return run_core(cc, src, td) or run_varstring(cc, src, td)


MUTANTS = [
    ("Ironwail's {N} index is ignored", "core",
     "\t\targ = arg * 10 + *str++ - '0';", "\t\tstr++;", 1),
    ("a value keeps its surrounding blanks", "core",
     "\t\t\t\twhile (value_dst != value && (value_dst[-1] == ' ' || value_dst[-1] == '\\t'))",
     "\t\t\t\twhile (0)", 1),
    ("Ironwail's trim, which ends the parse at an unquoted value", "core",
     "\t\t\t\t\t*--value_dst = 0;", "\t\t\t\t{ *value_dst = 0; value_dst--; }", 1),
    ("escapes are copied raw", "core",
     "\t\t\t\tif (*value_src == '\\\\' && value_src + 1 != cursor)", "\t\t\t\tif (0)", 1),
    ("the closing quote is kept", "core",
     "\t\t\t\tif (*value_src == '\\\"')\n", "\t\t\t\tif (0)\n", 1),
    ("the BOM is part of the first key", "core",
     "\t\tcursor += 3;\n", "\t\t;\n", 1),
    ("keys are looked up without the `$'", "core",
     "\tif (!localization.numindices || !key || !*key || *key != '$')\n\t\treturn NULL;\n\tkey++;",
     "\tif (!localization.numindices || !key || !*key)\n\t\treturn NULL;", 1),
    ("a collision is not probed past", "core",
     "\t\twhile (localization.indices[pos])\n\t\t{", "\t\tif (localization.indices[pos])\n\t\t{", 1),
    ("lookups stop at the first slot", "core",
     "\t\t++pos;\n\t\tif (pos == localization.numindices)\n\t\t\tpos = 0;\n\t} while (pos != end);",
     "\t\tbreak;\n\t} while (pos != end);", 1),
    ("placeholders count with no table", "core",
     "\tif (!localization.numindices)\n\t\treturn 0;\n\twhile (*str)", "\twhile (*str)", 1),
    ("UTF-8 is left as bytes", "core",
     "\t\tUTF8_ToQuake (value, strlen (value) + 1, value);", "\t\t;", 1),
    ("transliteration runs before the lines are split", "core",
     "\t\t\t/* an unquoted value an escape shortened ends at value_dst */",
     "\t\t\tUTF8_ToQuake (value, strlen (value) + 1, value);", 1),
    ("the formatter overruns its buffer", "core",
     "\t\tif (insert_len > space_left)\n\t\t\tinsert_len = space_left;\n", "", 1),
    ("the zip read never seeks", "core",
     "if (ofs > (mz_uint64) LONG_MAX || fseek (f, (long) ofs, SEEK_SET) != 0)", "if (0)", 1),
    ("Hexen II's progs are localised too", "pr",
     "#ifndef H2W\n\tif (PF_QuakeProgs ())\n\t\treturn PF_QuakeVarString (first);",
     "#ifndef H2W\n\tif (1)\n\t\treturn PF_QuakeVarString (first);", 1),
    ("the format's own placeholders are ignored", "pr",
     "\tif (LOC_HasPlaceholders (format))\n", "\tif (0)\n", 1),
    ("arguments are not localised", "pr",
     "\treturn LOC_GetString (G_STRING(OFS_PARM0 + idx * 3));", "\treturn G_STRING(OFS_PARM0 + idx * 3);", 1),
    ("the format starts at the wrong argument", "pr",
     "\t\tint offset = first + 1;", "\t\tint offset = first;", 1),
    ("joined arguments are not localised", "pr",
     "\t\t\ts = q_strlcat (out, LOC_GetString (G_STRING(OFS_PARM0 + i * 3)), sizeof(out));",
     "\t\t\ts = q_strlcat (out, G_STRING(OFS_PARM0 + i * 3), sizeof(out));", 1),
    ("WriteString is not localised", "pr",
     "\t\tMSG_WriteString (WriteDest(), LOC_GetString (G_STRING(OFS_PARM1)));",
     "\t\tMSG_WriteString (WriteDest(), G_STRING(OFS_PARM1));", 1),
    ("the table outlives the mount", "glue",
     "\tif (!loc_stale && loc_generation == FS_QuakeGeneration ())", "\tif (!loc_stale)", 1),
    ("no English fallback", "glue",
     '\t\tLOC_LoadFile ("localization/loc_english.txt");', "\t\t;", 1),
    ("the kpf is looked for in id1 only", "glue", "for (up = 1; up >= 0; up--)", "for (up = 0; up >= 0; up--)", 1),
    ("a language change keeps the old file", "glue", "\tloc_stale = true;\n}", "}", 1),
    ("LOC_Init never runs", "host", "\tLOC_Init ();", "", 1),
    ("LOC_Init never runs on h2ded", "svhost", "\tLOC_Init ();", "", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:60], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


def main():
    cc = os.environ.get("CC", "cc")
    srcs = {"core": CORE.read_text(), "glue": GLUE.read_text(), "pr": PR_CMDS.read_text(),
            "host": HOST.read_text(), "svhost": SV_HOST.read_text(), "cmake": CMAKE.read_text(), "rs": QUAKEFS_RS.read_text()}
    with tempfile.TemporaryDirectory() as td:
        with zipfile.ZipFile(Path(td) / "QuakeEX.kpf", "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("localization/loc_english.txt", ENGLISH.encode("utf-8"))
            z.writestr("localization/loc_french.txt", FRENCH.encode("utf-8"))
            z.writestr("pics/unrelated.lmp", b"\0" * 64)
        (Path(td) / "notazip.kpf").write_bytes(b"PACK" + b"\0" * 64)
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL:\n" + err)
        missed = []
        for name, which, old, new, count in MUTANTS:
            if not check(cc, apply(srcs, which, old, new, count), td):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS the 2021 rerelease's $ strings print their text in the Quake VM (#1291): %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()
