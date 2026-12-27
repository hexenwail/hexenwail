#!/usr/bin/env python3
"""The 2021 Quake rerelease's `$' strings print their text in the Quake VM (#1291).

The rerelease's progs.dat prints keys such as "$qc_need_gold_key", with {}
and {N} placeholders for the arguments after them.  The text is in
localization/loc_<language>.txt inside QuakeEX.kpf, a zip beside the
rerelease's id1.  engine/rust/src/localization.rs ports Ironwail's parser,
lookup, formatter and UTF-8 transliteration (d5979e28, Quake/common.c)
and loads the table for whatever Quake PAK is mounted; pr_cmds.c's
PF_QuakeVarString and PF_WriteString use it for Quake's progs alone.

No rerelease data is on the dev box and none may be committed, so this
writes a synthetic QuakeEX.kpf (a deflated zip, as the rerelease's is) with
an English and a French loc file and checks:

  - localization.rs, linked to miniz.c, reads the entry out of the zip, parses
    it as Ironwail does (comments, a BOM, quotes, escapes, whitespace, a
    line with no `='), looks keys up by "$name" only, survives 600 keys'
    worth of hash collisions, transliterates UTF-8 to Quake's characters,
    and formats {} / {N};
  - PF_QuakeVarString and PF_QuakeStringArg, compiled from pr_cmds.c against
    stubs, concatenate plain arguments, format a localised one, and leave a
    string with no table untouched (an original id1's progs is unchanged);
  - Quake's progs alone take that path, WriteString is localised and both
    hosts call LOC_Init. Exercise the cvar callback, SDL locale selection,
    mount lifetime, search path and archive precedence and English fallback
    with both client and h2ded builds of the Rust module.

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
RUST = ROOT / "engine/rust/src"
CORE = RUST / "localization.rs"
PR_CMDS = H2S / "pr_cmds.c"
HOST = ROOT / "engine/hexen2/host.c"
SV_HOST = ROOT / "engine/hexen2/server/host.c"
QUAKEFS_RS = RUST / "quakefs.rs"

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
typedef int qboolean;
#include "localization.h"
struct cvar_s;
#include "cvar.h"
static cvar_t *language;
static unsigned generation;
static int mounted, loads;
static const char *override;
static const char *pak = "id1/pak0.pak";
void Cvar_RegisterVariable (cvar_t *var) { language = var; }
void Cvar_SetCallback (cvar_t *var, cvarcallback_t callback) { var->callback = callback; }
unsigned FS_QuakeGeneration (void) { return generation; }
int FS_QuakeMode (void) { return mounted; }
const char *FS_QuakePak (void) { return pak; }
unsigned char *FS_LoadMallocFile (const char *name, unsigned *id)
{
	loads++;
	if (override && !strcmp (name, "localization/loc_english.txt"))
		return (unsigned char *) strdup (override);
	return NULL;
}
#include <stdarg.h>
char *va (const char *fmt, ...)
{
	static char buf[1024];
	va_list ap;
	va_start (ap, fmt);
	vsnprintf (buf, sizeof(buf), fmt, ap);
	va_end (ap);
	return buf;
}
static int diagnostics;
void CON_Printf (unsigned flags, const char *fmt, ...)
{
	if (flags == 2 && strstr (fmt, "malformed comment")) diagnostics++;
}
#ifndef SERVERONLY
typedef struct { const char *language, *country; } Locale;
static int queries, freed;
Locale **SDL_GetPreferredLocales (int *n)
{
	static Locale langs[] = {{NULL, NULL}, {"xx", NULL}, {"FR", NULL}, {"en", NULL}};
	Locale **prefs = malloc (4 * sizeof(*prefs));
	queries++;
	*n = 4;
	for (int i = 0; i < *n; i++) prefs[i] = &langs[i];
	return prefs;
}
void SDL_free (void *p) { freed++; free (p); }
#endif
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
static int test_core (int argc, char **argv)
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
	CHECK (LOC_FormatWith ("{}", arg, NULL, NULL, 0) == 0, "no space for a terminator");
	CHECK (UTF8_ToQuake (out, 2, "Ж") == 2 && !strcmp (out, "Z"), "partial two-byte remap");
	CHECK (UTF8_ToQuake (out, sizeof(out), "·▶〚〛←\xf0\x9f\x98\x80") == 7 &&
	       !strcmp (out, "\5\15\20\21\177\13"), "Quake glyphs and an unknown codepoint");
	CHECK (UTF8_ToQuake (out, sizeof(out), "\xc3X!\xf0\x90") == 4 &&
	       !strcmp (out, "\13!\13"), "bad UTF-8 consumes the offending byte");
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
#define PR_EXEC_LIVE
size_t VM_AppendString (char *, size_t, size_t, const char *);
#define true 1
#define false 0
#define OFS_PARM0 4
static int pr_argc;
static const char *parms[8];
#define G_STRING(o) (parms[((o) - OFS_PARM0) / 3])
static void Con_Printf (const char *f, ...) { (void) f; }
static void Con_DPrintf (const char *f, ...) { (void) f; }
@ARG@
@VAR@
static const char *call (int first, int n, const char *a, const char *b, const char *c)
{
	parms[0] = a; parms[1] = b; parms[2] = c;
	pr_argc = n;
	return PF_QuakeVarString (first);
}
static int test_vm (void)
{
	CHECK (LOC_ParseText (strdup ("a = abc\\nxyz\na = second\nempty=\n")) == 3, "unquoted escapes");
	IS ("$a", "abc\nxyz");
	IS ("$empty", "");
	char *text = malloc (256);
	LOC_Init ();
	CHECK (language && !strcmp (language->name, "quake_language") &&
	       !strcmp (language->string, "auto") && language->flags == CVAR_ARCHIVE &&
	       language->callback, "quake_language is registered and archived");
	if (!language || !language->callback) return 1;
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

	mounted = 1;
	generation++;
	pak = "./id1/pak0.pak";
	CHECK (!strcmp (LOC_GetString ("plain"), "plain") && !loads, "lazy lookup");
#ifdef SERVERONLY
	CHECK (!strcmp (LOC_GetString ("$qc_gold_key"), "You need the gold key"), "server auto is English");
#else
	CHECK (!strcmp (LOC_GetString ("$qc_gold_key"), "Il vous faut la cle d'or"),
	       "auto uses first supported SDL locale");
	CHECK (queries == 1 && freed == 1, "release SDL locales");
#endif
	CHECK (LOC_HasPlaceholders ("{}") && loads == 1, "cached until cvar or mount changes");
	language->string = "klingon";
	language->callback (language);
	CHECK (!strcmp (LOC_GetString ("$qc_gold_key"), "You need the gold key"),
	       "English fallback from parent before id1");
	CHECK (diagnostics > 0, "malformed comment reported through the developer console");
	language->string = "italian";
	language->callback (language);
	CHECK (!strcmp (LOC_GetString ("$qc_gold_key"), "italiano"), "second KPF in id1");
	language->string = "english";
	language->callback (language);
	override = "qc_gold_key = custom";
	CHECK (!strcmp (LOC_GetString ("$qc_gold_key"), "custom"), "loose file overrides KPF");
	generation++;
	mounted = 0;
	CHECK (!LOC_HasPlaceholders ("{}") && !strcmp (LOC_GetString ("$qc_gold_key"), "$qc_gold_key"),
	       "unmount clears table even on a placeholder check");
	generation++;
	mounted = 1;
	pak = "";
	CHECK (!strcmp (LOC_GetString ("$qc_gold_key"), "$qc_gold_key"), "no pak means no table");
	return fails != 0;
}
int main (int argc, char **argv)
{
	return test_core (argc, argv) || test_vm ();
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


def source_checks(src):
    errs = []
    pr, host, rs = src["pr"], src["host"], src["rs"]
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
    if 'pub unsafe extern "C" fn FS_QuakePak() -> *const c_char {' not in rs:
        errs.append("quakefs.rs does not export FS_QuakePak")
    return errs


def build(cc, td, src, *, server=False, mutant=None):
    # Compile the complete port with the same ABI types used by the engine,
    # not a second miniz or cvar layout. Only the filesystem is substituted.
    rs = src["rs"]
    archive = rs[rs.index("pub type MzFileReadFunc"):rs.index("/// `mz_zip_archive_file_stat`")]
    name = "server" if server else "client"
    library = "mutant.a" if mutant == "core" else name + ".a"
    obj = "mutant.o" if mutant == "pr" else name + ".o"
    if mutant != "pr":
        (td / "localization.rs").write_text(src["core"])
        append = function((RUST / "pr_builtins.rs").read_text(), 'pub unsafe extern "C" fn VM_AppendString(')
        (td / "driver.rs").write_text(f'''
#![no_std]
#![allow(dead_code)]
use core::ffi::c_char;
type Text = *const c_char;
#[no_mangle]
{append}
#[path = "{RUST / "cvar.rs"}"] mod cvar;
#[path = "{RUST / "quakestore.rs"}"] mod quakestore;
mod quakefs {{
    use core::ffi::{{c_int, c_void}};
    {archive}
}}
mod localization;
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {{
    extern "C" {{ fn abort() -> !; }}
    unsafe {{ abort() }}
}}
// compiler_builtins references this even with panic=abort, as in lib.rs.
#[no_mangle]
pub extern "C" fn rust_eh_personality() {{}}
''')
        rustc = [os.environ.get("RUSTC", "rustc"), "--edition=2021", "--crate-type=staticlib",
                 "-Cpanic=abort", "driver.rs", "-o", library]
        if server:
            rustc += ["--cfg", 'feature="h2ded_target"']
        subprocess.run(rustc, cwd=td, check=True)
    if mutant != "core":
        arg = function(src["pr"], "static const char *PF_QuakeStringArg (int idx, void *userdata)")
        var = function(src["pr"], "static char *PF_QuakeVarString (int first)")
        (td / "main.c").write_text(CORE_MAIN + VARSTRING_MAIN.replace("@ARG@", arg).replace("@VAR@", var))
        cmd = [cc, "-std=gnu99", "-I", str(H2S), "-c", "main.c", "-o", obj]
        if server:
            cmd.append("-DSERVERONLY")
        subprocess.run(cmd, cwd=td, check=True)
    subprocess.run([cc, "-Wl,--gc-sections", obj, library, "miniz.o", "-o", name],
                   cwd=td, check=True)
    r = subprocess.run(["./" + name, "QuakeEX.kpf", "notazip.kpf"], cwd=td, capture_output=True)
    if r.returncode:
        return r.stdout.decode("latin-1") or f"{name} exited {r.returncode}"


MUTANTS = [
    ("Ironwail's {N} index is ignored", "core",
     "arg = arg.checked_mul(10)?.checked_add(*p as c_int - 48)?;", "arg = 0;", 1),
    ("a value keeps its surrounding blanks", "core",
     "while written > value &&", "while false &&", 1),
    ("an unquoted value ends the parse", "core",
     "count += 1;", """count += 1; if !line.contains(&b'"') { break; }""", 1),
    ("escapes are copied raw", "core", r"if ch == b'\\' &&", "if false &&", 1),
    ("the closing quote is kept", "core", """&& line[read] != b'"'""", "", 1),
    ("the BOM is part of the first key", "core", "{ 3 } else { 0 };", "{ 0 } else { 0 };", 1),
    ("keys are looked up without the `$'", "core",
     "|| *key != b'$' as c_char {\n        return null();\n    }\n    let key = key.add(1);",
     "{ return null(); }", 1),
    ("a collision is not probed past", "core", "while *INDICES.add(pos)", "if *INDICES.add(pos)", 1),
    ("lookups stop at the first slot", "core", "pos = (pos + 1) % SLOTS;", "return null();", 1),
    ("placeholders count with no table", "core", "if SLOTS == 0 {", "if false {", 1),
    ("UTF-8 is left as bytes", "core", "UTF8_ToQuake(dst, written - value + 1, dst);", "", 1),
    ("transliteration runs before the lines are split", "core",
     "if let Some(count) = parse(", "UTF8_ToQuake(text, size, text);\n    if let Some(count) = parse(", 1),
    ("the formatter overruns its buffer", "core", ".min(len - 1 - written)", "", 1),
    ("the zip read never seeks", "core", "fseek(f, offset as c_long, 0) != 0", "false", 1),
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
     "\t\t\ts = VM_AppendString (out, sizeof(out), s, LOC_GetString (G_STRING(OFS_PARM0 + i * 3)));",
     "\t\t\ts = VM_AppendString (out, sizeof(out), s, G_STRING(OFS_PARM0 + i * 3));", 1),
    ("WriteString is not localised", "pr",
     "\t\tMSG_WriteString (WriteDest(), LOC_GetString (G_STRING(OFS_PARM1)));",
     "\t\tMSG_WriteString (WriteDest(), G_STRING(OFS_PARM1));", 1),
    ("the table outlives the mount", "core", "!STALE && GENERATION == generation", "!STALE", 1),
    ("no English fallback", "core", 'load(c"localization/loc_english.txt".as_ptr());', "", 1),
    ("the kpf is looked for in id1 only", "core", "[parent(id1), Some(id1)]", "[Some(id1)]", 1),
    ("a language change keeps the old file", "core", "    STALE = true;", "", 1),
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
    srcs = {"core": CORE.read_text(), "pr": PR_CMDS.read_text(), "host": HOST.read_text(),
            "svhost": SV_HOST.read_text(), "rs": QUAKEFS_RS.read_text()}
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        subprocess.run([cc, "-c", str(H2S / "miniz.c"), "-o", str(td / "miniz.o")], check=True)
        (td / "id1").mkdir()
        with zipfile.ZipFile(td / "id1/QuakeEX.kpf", "w") as z:
            z.writestr("localization/loc_english.txt", "qc_gold_key = wrong directory")
            z.writestr("localization/loc_italian.txt", "qc_gold_key = italiano")
        with zipfile.ZipFile(Path(td) / "QuakeEX.kpf", "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("localization/loc_english.txt", ENGLISH.encode("utf-8"))
            z.writestr("localization/loc_french.txt", FRENCH.encode("utf-8"))
            z.writestr("pics/unrelated.lmp", b"\0" * 64)
        (Path(td) / "notazip.kpf").write_bytes(b"PACK" + b"\0" * 64)
        err = "\n".join(source_checks(srcs)) or build(cc, td, srcs) or build(cc, td, srcs, server=True)
        if err:
            sys.exit("FAIL:\n" + err)
        missed = []
        # Reuse the unchanged half of the client fixture. Compilation failures
        # are errors, not proof that a behavioural mutant was caught.
        for name, which, old, new, count in MUTANTS:
            mutant = apply(srcs, which, old, new, count)
            if source_checks(mutant):
                continue
            if not build(cc, td, mutant, mutant=which):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS the 2021 rerelease's $ strings print their text in the Quake VM (#1291): %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()
