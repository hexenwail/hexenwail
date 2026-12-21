#!/usr/bin/env python3
"""engine/cmake/EmbedSpirv.cmake embeds exactly the SPIR-V the SDL_GPU
backend loads (GitHub #340, decision 6).

USE_SDL_GPU builds link <build>/engine/generated/spirv_gen.c, which
EmbedSpirv.cmake writes from <build>/engine/generated/spirv/*.vk.spv: one
uint32_t array per row of engine/h2shared/gl_progid_refl.h plus the rg_spirv[]
table rg_shader.c looks blobs up in by R_Program_Blob's name.  A blob missing
from that table is a program -gpu cannot build, found only at run time on the
first frame that wants it.  So this runs the real script against fixtures
(needs cmake and a C compiler; ci.yml runs it under `nix develop`):

  * the table has every row of the checked-in gl_progid_refl.h, sorted, and
    nothing else -- the .gl.spv twins are not embedded;
  * compiled and run with engine/h2shared/rg_spirv.h, every entry's words and
    byte size are the file's;
  * a little-endian and a big-endian file give the same words;
  * two runs write the same bytes, and no fixture path reaches the output;
  * the script FAILS on a row with no blob, a blob with no row, a size that is
    not whole words, a truncated header, and a file without the SPIR-V magic number;
  * #340 P7b: with DXIL_DIR / MSL_DIR every row carries its .dxil bytes
    exactly and its .msl plus one NUL the size leaves out, as C sees them
    too; with one dir the other format is NULL / 0 on every row, with none
    both are; a row missing its .dxil or .msl, or an empty file, FAILS.

  --generated FILE --spirv-dir DIR
      instead check a real build's spirv_gen.c against the .vk.spv beside it
      (shaders-spirv.yml, after shaders_spirv): same names, same words.

      Add --native-dir DIR to compare embedded DXIL and MSL with their files.
"""
from itertools import zip_longest
from pathlib import Path
import argparse
import filecmp
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
REFL_ROW = re.compile(r'^\s*\{ "([a-z0-9_]+\.(?:vert|frag|comp))", RPROG_REFL_', re.M)
errors = []


def fail(msg):
    errors.append(msg)


def read_shader_table(path):
    try:
        return path.read_text(encoding="utf-8")
    except UnicodeDecodeError as exc:
        raise UnicodeError(f"{path}: invalid UTF-8 at byte {exc.start}") from exc


def refl_names(path):
    names = REFL_ROW.findall(read_shader_table(path))
    seen = set()
    for name in names:
        if name in seen:
            fail(f"{path}: duplicate shader reflection name: {name}")
            return []
        seen.add(name)
    if not names:
        fail(f"{path}: no shader reflection rows found")
    return names


def fake_words(name, n=12):
    """A deterministic module-shaped word stream for blob NAME."""
    seed = sum(ord(c) * (i + 1) for i, c in enumerate(name))
    words = [0x07230203, 0x00010000, 0x0008000B, 0x40 + seed % 97, 0]
    words += [(seed * 2654435761 + i * 40503) & 0xFFFFFFFF for i in range(n + seed % 5)]
    return words


def write_spv(path, words, big=False):
    path.write_bytes(struct.pack((">" if big else "<") + "%dI" % len(words), *words))


def embed(root, spv_dir, refl, out, dxil_dir=None, msl_dir=None):
    extra = []
    if dxil_dir:
        extra.append("-DDXIL_DIR=%s" % dxil_dir)
    if msl_dir:
        extra.append("-DMSL_DIR=%s" % msl_dir)
    r = subprocess.run(["cmake", "-DSPV_DIR=%s" % spv_dir, "-DREFL=%s" % refl,
                        "-DOUT_FILE=%s" % out] + extra + ["-P",
                        str(root / "engine/cmake/EmbedSpirv.cmake")],
                       capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def fake_native(name, kind):
    """Deterministic DXIL-like bytes or MSL-like text for blob NAME, with
    every byte value somewhere in the DXIL (0x00 and 0xff included)."""
    if kind == "msl":
        return ("#include <metal_stdlib>\n// %s\nvertex float4 main0() { return 0; }\n" % name).encode()
    seed = sum(ord(c) for c in name)
    return b"DXBC" + bytes((seed + i * 7) & 0xFF for i in range(300 + seed % 13))


ROW = re.compile(r'\s*\{ "([^"]+)", (\w+), sizeof\((\w+)\), (\w+), (\d+), (\w+), (\d+) \}\s*(?:,|$)')


def array_values(match, token):
    body = match.group(2)
    pos = 0
    while pos < len(body):
        item = token.match(body, pos)
        if not item:
            if body[pos:].strip():
                fail("generated table: malformed initializer for " + match.group(1))
            return
        yield int(item.group(1), 16)
        pos = item.end()


WORD = re.compile(r"\s*(0x[0-9a-fA-F]{8})\s*(?:,|$)")
BYTE = re.compile(r"\s*(0x[0-9a-fA-F]{2})\s*(?:,|$)")


def parse_generated(text, native=None):
    """{name: [words]} from a spirv_gen.c, plus the table's names in order.
    With `native` a dict, also fills native[name] = {"dxil": bytes|None,
    "dxil_size": n, "msl": ..., "msl_size": n} from the byte arrays."""
    arrays, barrays = {}, {}
    for m in re.finditer(r"static const uint32_t (\w+)\[\] = \{(.*?)\};", text, re.S):
        if m.group(1) in arrays:
            fail("generated table: duplicate array definition: " + m.group(1))
            continue
        arrays[m.group(1)] = list(array_values(m, WORD))
    if native is not None:
        for m in re.finditer(r"static const unsigned char (\w+)\[\] = \{(.*?)\};", text, re.S):
            if m.group(1) in arrays or m.group(1) in barrays:
                fail("generated table: duplicate array definition: " + m.group(1))
                continue
            barrays[m.group(1)] = bytes(array_values(m, BYTE))
    table = re.search(r"const rg_spirv_t rg_spirv\[\] = \{(.*?)\n\};", text, re.S)
    body = table.group(1) if table else ""
    pos = 0
    out, order = {}, []
    while pos < len(body):
        row_match = ROW.match(body, pos)
        if not row_match:
            if body[pos:].strip():
                fail("generated table: malformed rg_spirv[] row %d" % (len(order) + 1))
            break
        pos = row_match.end()
        name, sym, sym2, dsym, dsize, msym, msize = row_match.groups()
        order.append(name)
        if sym != sym2 or sym not in arrays:
            fail("generated table: %s points at %s / sizeof(%s)" % (name, sym, sym2))
            continue
        out[name] = arrays[sym]
        if native is not None:
            row = {}
            for kind, s, n in (("dxil", dsym, int(dsize)), ("msl", msym, int(msize))):
                if s == "NULL":
                    if n:
                        fail("generated table: %s has no %s but a size of %d" % (name, kind, n))
                    row[kind] = None
                elif s not in barrays:
                    fail("generated table: %s %s points at %s, not an array" % (name, kind, s))
                    row[kind] = None
                else:
                    row[kind] = barrays[s]
                row[kind + "_size"] = n
            native[name] = row
    return out, order


def compile_and_dump(root, gen, work, cc):
    """Build the generated file with rg_spirv.h and dump what C sees."""
    main = work / "dump.c"
    main.write_text(
        '#include <stdio.h>\n#include "rg_spirv.h"\n'
        "int main (void)\n{\n\tint i;\n\tsize_t w;\n"
        "\tfor (i = 0; i < rg_spirv_count; i++)\n\t{\n"
        '\t\tprintf ("%s %u", rg_spirv[i].name, (unsigned) rg_spirv[i].size);\n'
        "\t\tif (((size_t) rg_spirv[i].code) % 4)\n\t\t\tprintf (\" MISALIGNED\");\n"
        "\t\tfor (w = 0; w < rg_spirv[i].size / 4; w++)\n"
        '\t\t\tprintf (" %08x", (unsigned) rg_spirv[i].code[w]);\n'
        '\t\tprintf ("\\n");\n\t}\n\treturn 0;\n}\n')
    exe = work / "dump"
    r = subprocess.run([*cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-DUSE_SDL_GPU",
                        "-I", str(root / "engine/h2shared"), str(gen), str(main), "-o", str(exe)],
                       capture_output=True, text=True)
    if r.returncode:
        fail("spirv_gen.c does not compile cleanly with rg_spirv.h:\n" + r.stderr[-2000:])
        return None
    r = subprocess.run([str(exe)], capture_output=True, text=True, check=True)
    seen = {}
    for line in r.stdout.splitlines():
        parts = line.split()
        if "MISALIGNED" in parts:
            fail("rg_spirv[] entry %s is not 4-byte aligned" % parts[0])
            parts.remove("MISALIGNED")
        seen[parts[0]] = (int(parts[1]), [int(w, 16) for w in parts[2:]])
    return seen


def fnv(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def compile_and_dump_native(root, gen, work, cc):
    """What C sees of each row's DXIL and MSL: size, FNV-1a of the bytes,
    and for MSL whether the byte past its size is a NUL.  SDL's Metal driver
    takes the size (initWithBytes:length:), so the NUL is only there to make
    the source a C string for anything that prints it."""
    main = work / "dumpn.c"
    main.write_text(
        '#include <stdio.h>\n#include "rg_spirv.h"\n'
        "static unsigned fnv (const unsigned char *p, size_t n)\n{\n"
        "\tunsigned h = 2166136261u;\n\tsize_t i;\n"
        "\tfor (i = 0; i < n; i++)\n\t\th = (h ^ p[i]) * 16777619u;\n\treturn h;\n}\n"
        "int main (void)\n{\n\tint i;\n"
        "\tfor (i = 0; i < rg_spirv_count; i++)\n\t{\n"
        "\t\tconst rg_spirv_t *e = &rg_spirv[i];\n"
        '\t\tprintf ("%s %d %u %u %d %u %u %d\\n", e->name,\n'
        "\t\t\te->dxil != NULL, (unsigned) e->dxil_size, e->dxil ? fnv (e->dxil, e->dxil_size) : 0u,\n"
        "\t\t\te->msl != NULL, (unsigned) e->msl_size, e->msl ? fnv (e->msl, e->msl_size) : 0u,\n"
        "\t\t\te->msl ? e->msl[e->msl_size] == 0 : -1);\n\t}\n\treturn 0;\n}\n")
    exe = work / "dumpn"
    r = subprocess.run([*cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-DUSE_SDL_GPU",
                        "-I", str(root / "engine/h2shared"), str(gen), str(main), "-o", str(exe)],
                       capture_output=True, text=True)
    if r.returncode:
        fail("spirv_gen.c with DXIL/MSL does not compile cleanly with rg_spirv.h:\n" + r.stderr[-2000:])
        return None
    r = subprocess.run([str(exe)], capture_output=True, text=True, check=True)
    seen = {}
    for line in r.stdout.splitlines():
        p = line.split()
        seen[p[0]] = tuple(int(x) for x in p[1:])
    return seen


def native_checks(root, names, refl, spv, tmp, cc, spv_only):
    """#340 P7b: DXIL_DIR / MSL_DIR embed every row's bytes exactly."""
    dx, ms = tmp / "dxil-fixture-dir", tmp / "msl-fixture-dir"
    dx.mkdir()
    ms.mkdir()
    want = {}
    for n in names:
        want[n] = (fake_native(n, "dxil"), fake_native(n, "msl"))
        (dx / (n + ".dxil")).write_bytes(want[n][0])
        (ms / (n + ".msl")).write_bytes(want[n][1])
    gen = tmp / "gen-native.c"
    rc, log = embed(root, spv, refl, gen, dxil_dir=dx, msl_dir=ms)
    if rc:
        fail("EmbedSpirv failed with DXIL_DIR and MSL_DIR:\n" + log[-2000:])
        return
    text = gen.read_text()
    if "dxil-fixture-dir" in text or "msl-fixture-dir" in text:
        fail("EmbedSpirv writes a DXIL/MSL fixture path into spirv_gen.c")
    rc, log = embed(root, spv, refl, tmp / "gen-native2.c", dxil_dir=dx, msl_dir=ms)
    if rc:
        fail("Repeat EmbedSpirv run with DXIL/MSL failed:\n" + log[-2000:])
        return
    if gen.read_bytes() != (tmp / "gen-native2.c").read_bytes():
        fail("EmbedSpirv with DXIL/MSL is not deterministic")
    native = {}
    parse_generated(text, native)
    for n in names:
        row = native.get(n)
        if not row:
            fail("rg_spirv[] has no row %s with DXIL/MSL" % n)
            continue
        if row["dxil"] != want[n][0] or row["dxil_size"] != len(want[n][0]):
            fail("rg_spirv[] %s: DXIL bytes or size differ from the file" % n)
        # The MSL array carries one NUL past the source; the size leaves it out.
        if row["msl"] != want[n][1] + b"\0" or row["msl_size"] != len(want[n][1]):
            fail("rg_spirv[] %s: MSL is not the file plus a NUL, with the file's size" % n)
    seen = compile_and_dump_native(root, gen, tmp, cc)
    if seen is not None:
        for n in names:
            d, m = want[n]
            exp = (1, len(d), fnv(d), 1, len(m), fnv(m), 1)
            if seen.get(n) != exp:
                fail("compiled rg_spirv[] %s: DXIL/MSL seen as %s, expected %s" % (n, seen.get(n), exp))
    # Reconfigure the existing output: both -> DXIL only -> MSL only.
    # A disabled format must become NULL / 0 even if its input files still exist.
    for kind, other, directory, index in (("dxil", "msl", dx, 0), ("msl", "dxil", ms, 1)):
        rc, log = embed(root, spv, refl, gen, **{kind + "_dir": directory})
        if rc:
            fail("EmbedSpirv failed with %s alone:\n%s" % (kind, log[-1500:]))
            continue
        only = {}
        _, order = parse_generated(gen.read_text(), only)
        if order != sorted(names):
            fail("%s alone: shader inventory differs from the reflection header" % kind)
        for n in names:
            data = want[n][index]
            expected = data + b"\0" if kind == "msl" else data
            if only.get(n) != {kind: expected, kind + "_size": len(data),
                               other: None, other + "_size": 0}:
                fail("%s alone: incorrect native shader entry for %s" % (kind, n))
    # Disabling the last native format must restore the SPIR-V-only output,
    # including removal of now-unreferenced native arrays.
    rc, log = embed(root, spv, refl, gen)
    if rc:
        fail("EmbedSpirv failed after disabling native formats:\n" + log[-1500:])
    elif not filecmp.cmp(gen, spv_only, shallow=False):
        fail("Disabling native formats did not restore the SPIR-V-only table")
    # Refusals: a row whose DXIL or MSL is missing, an empty file.
    victim = names[len(names) // 3]
    for kind, d in (("dxil", dx), ("msl", ms)):
        bad = tmp / ("bad-" + kind)
        shutil.copytree(d, bad)
        blob = bad / ("%s.%s" % (victim, kind))
        blob.unlink()
        args = {"dxil_dir": bad if kind == "dxil" else dx, "msl_dir": bad if kind == "msl" else ms}
        for state in ("missing", "empty"):
            if state == "empty":
                blob.touch()
            rc, log = embed(root, spv, refl, tmp / ("bad-%s-%s.c" % (state, kind)), **args)
            if rc == 0:
                fail("EmbedSpirv accepted %s shader %s" % (state, blob.name))
            elif blob.name not in log:
                fail("EmbedSpirv refused %s shader %s without naming it:\n%s" %
                     (state, blob.name, log[-800:]))


def fixture_checks(root):
    if not shutil.which("cmake"):
        fail("cmake not on PATH -- run under `nix develop`")
        return
    command = os.environ.get("CC", "cc")
    try:
        cc = [command] if shutil.which(command) else shlex.split(command)
    except ValueError as exc:
        fail(f"Invalid CC: {exc}")
        return
    if not cc or not shutil.which(cc[0]):
        fail(f"C compiler {command!r} not found -- check CC or run under `nix develop`")
        return
    refl = root / "engine/h2shared/gl_progid_refl.h"
    names = refl_names(refl)
    if not names:
        return
    if len(names) < 10:
        fail("gl_progid_refl.h: only %d rows parsed" % len(names))
        return
    with tempfile.TemporaryDirectory(prefix="embed-spirv-") as tmp:
        tmp = Path(tmp)
        spv = tmp / "spirv-fixture-dir"
        spv.mkdir()
        expect = {}
        for i, n in enumerate(names):
            expect[n] = fake_words(n)
            # Every third file big-endian: the words must come out the same.
            write_spv(spv / (n + ".vk.spv"), expect[n], big=(i % 3 == 1))
            write_spv(spv / (n + ".gl.spv"), [0x07230203, 0xDEADBEEF, 0, 0, 0])
        gen1 = tmp / "gen1.c"
        rc, log = embed(root, spv, refl, gen1)
        if rc:
            fail("EmbedSpirv failed on a complete fixture:\n" + log[-2000:])
            return
        b1 = gen1.read_bytes()
        # Backdate the output so even coarse filesystem clocks detect a rewrite.
        os.utime(gen1, (946684800, 946684800))
        stamp = gen1.stat().st_mtime_ns
        rc, log = embed(root, spv, refl, gen1)
        if rc:
            fail("Repeat EmbedSpirv run failed:\n" + log[-2000:])
            return
        if gen1.stat().st_mtime_ns != stamp:
            fail("EmbedSpirv touched an unchanged output")
        if b1 != gen1.read_bytes():
            fail("EmbedSpirv is not deterministic: two runs on one input differ")
        if str(tmp).encode() in b1 or b"spirv-fixture-dir" in b1:
            fail("EmbedSpirv writes a build path into spirv_gen.c")
        # Same path and byte count, different payload: the output must refresh.
        changed = names[0]
        expect[changed][-1] ^= 1
        write_spv(spv / (changed + ".vk.spv"), expect[changed])
        rc, log = embed(root, spv, refl, gen1)
        if rc:
            fail("EmbedSpirv failed after a shader changed:\n" + log[-2000:])
            return
        if gen1.stat().st_mtime_ns == stamp:
            fail("EmbedSpirv preserved the timestamp after a shader changed")
        native = {}
        got, order = parse_generated(gen1.read_text(), native)
        if any(r["dxil"] is not None or r["msl"] is not None or r["dxil_size"] or r["msl_size"]
               for r in native.values()):
            fail("EmbedSpirv with no DXIL_DIR / MSL_DIR must give every row NULL, 0 for both")
        native_checks(root, names, refl, spv, tmp, cc, gen1)
        if order != sorted(names):
            missing = sorted(set(names) - set(order))
            extra = sorted(set(order) - set(names))
            fail("rg_spirv[] is not gl_progid_refl.h's rows, sorted: missing %s, extra %s%s"
                 % (missing, extra, "" if missing or extra else " (order differs)"))
        for n in names:
            if n in got and got[n] != expect[n]:
                fail("rg_spirv[] %s: words differ from the .vk.spv" % n)
        seen = compile_and_dump(root, gen1, tmp, cc)
        if seen is not None:
            if sorted(seen) != sorted(names):
                fail("compiled table has %d entries, gl_progid_refl.h %d rows"
                     % (len(seen), len(names)))
            for n, (size, words) in seen.items():
                if n in expect and (size != 4 * len(expect[n]) or words != expect[n]):
                    fail("compiled rg_spirv[] %s: size %d / words do not match the file" % (n, size))

        # Refusals.
        def refuses(label, mutate, want, diagnostic=""):
            d = tmp / ("bad-" + label)
            shutil.copytree(spv, d)
            mutate(d)
            rc, log = embed(root, d, refl, tmp / ("bad-%s.c" % label))
            if rc == 0:
                fail("EmbedSpirv accepted %s" % label)
            elif want not in log:
                fail("EmbedSpirv refused %s without naming %r:\n%s" % (label, want, log[-800:]))
            # A stale generated table must not mask a broken shader directory.
            inspection = subprocess.run(
                [sys.executable, __file__, "--root", str(root), "--generated", str(gen1),
                 "--spirv-dir", str(d)], capture_output=True, text=True)
            if (inspection.returncode != 1 or want not in inspection.stdout
                    or diagnostic not in inspection.stdout):
                fail("generated inspection did not report %s:\n%s" %
                     (label, (inspection.stdout + inspection.stderr)[-800:]))
        victim = names[len(names) // 2]
        refuses("a row with no blob", lambda d: (d / (victim + ".vk.spv")).unlink(), victim)
        refuses("a blob with no row",
                lambda d: write_spv(d / "OFF.vk.spv", fake_words("OFF")), "OFF")
        refuses("a size that is not whole words",
                lambda d: (d / (victim + ".vk.spv")).write_bytes(
                    (d / (victim + ".vk.spv")).read_bytes() + b"\0\0"), victim)
        refuses("a truncated header",
                lambda d: write_spv(d / (victim + ".vk.spv"), fake_words(victim)[:4]),
                victim, "truncated SPIR-V header")
        refuses("a file with no magic number",
                lambda d: write_spv(d / (victim + ".vk.spv"), [0x12345678] * 8), victim)


def native_generated_checks(gen, native_dir, native):
    """A real build's DXIL / MSL arrays against <native_dir>/<name>.dxil|.msl."""
    n = 0
    for name, row in sorted(native.items()):
        for kind in ("dxil", "msl"):
            f = native_dir / ("%s.%s" % (name, kind))
            if row[kind] is None:
                if f.exists():
                    fail("%s: %s has no %s embedded, but %s exists" % (gen, name, kind, f))
                continue
            if not f.exists():
                fail("%s: %s embeds %s with no %s beside it" % (gen, name, kind, f))
                continue
            data = f.read_bytes()
            emb = row[kind]
            valid = (len(emb) == len(data) + 1 and emb.endswith(b"\0") and emb.startswith(data)
                     if kind == "msl" else emb == data)
            if not data:
                fail("%s: empty native shader" % f)
            elif not valid or row[kind + "_size"] != len(data):
                fail("%s: %s's %s differs from %s" % (gen, name, kind, f))
            n += 1
    if not n:
        fail("%s: --native-dir given but no row embeds DXIL or MSL" % gen)
    return n


def generated_checks(gen, spv_dir, root, native):
    got, order = parse_generated(read_shader_table(gen), native)
    header = root / "engine/h2shared/gl_progid_refl.h"
    names = refl_names(header)
    expected = set(names)
    if not names:
        return 0, 0
    else:
        for i, (want, got_name) in enumerate(zip_longest(sorted(names), order), 1):
            if want != got_name:
                fail(f"{gen}: rg_spirv[] row {i}: expected {want or '<end>'}, "
                     f"found {got_name or '<end>'}")
                break
    for blob in sorted(spv_dir.glob("*.vk.spv")):
        if blob.name.removesuffix(".vk.spv") not in expected:
            fail("%s: shader is not listed in %s" % (blob, header))
    total = 0
    for n in order:
        f = spv_dir / (n + ".vk.spv")
        if not f.exists():
            fail("%s: no %s beside it" % (gen, f.name))
            continue
        data = f.read_bytes()
        total += len(data)
        if len(data) % 4:
            fail("%s: SPIR-V length %d is not a multiple of four bytes" % (f, len(data)))
            continue
        if len(data) < 20:
            fail("%s: truncated SPIR-V header (%d bytes, need 20)" % (f, len(data)))
            continue
        if data[:4] == b"\x03\x02\x23\x07":
            endian = "<"
        elif data[:4] == b"\x07\x23\x02\x03":
            endian = ">"
        else:
            fail("%s: invalid SPIR-V magic" % f)
            continue
        words = list(struct.unpack(endian + "%dI" % (len(data) // 4), data))
        if got.get(n) != words:
            fail("%s: %s differs from %s" % (gen, n, f))
    return len(order), total


def main(argv=None):
    errors.clear()
    ap = argparse.ArgumentParser(description="Test SDL_GPU shader embedding with fixtures, or inspect an existing build.")
    ap.add_argument("--root", type=Path, default=ROOT, help="source checkout containing the reflection header")
    ap.add_argument("--generated", type=Path, metavar="FILE", help="inspect this generated C table instead of running fixtures; requires --spirv-dir")
    ap.add_argument("--spirv-dir", type=Path, metavar="DIR", help="directory of .vk.spv files to compare with --generated")
    ap.add_argument("--native-dir", type=Path,
                    help="with --generated: also check the DXIL / MSL against this directory")
    a = ap.parse_args(argv)
    try:
        root = a.root.resolve()
        if a.generated or a.spirv_dir or a.native_dir:
            if not (a.generated and a.spirv_dir):
                ap.error("checking generated shaders requires both --generated and --spirv-dir")
            native = {} if a.native_dir else None
            n, total = generated_checks(a.generated, a.spirv_dir, root, native)
            what = "%s: %d blobs, %d bytes, each the .vk.spv beside it" % (a.generated, n, total)
            if a.native_dir:
                k = native_generated_checks(a.generated, a.native_dir, native)
                what += "; %d DXIL/MSL blobs, each the file in %s" % (k, a.native_dir)
        else:
            fixture_checks(root)
            what = ("EmbedSpirv.cmake embeds every gl_progid_refl.h row, sorted, word-exact in both "
                    "byte orders, deterministically, and rejects malformed shader inputs; DXIL / MSL "
                    "byte-exact per row when asked for, NULL / 0 when not (#340 P7b)")
    except subprocess.CalledProcessError as exc:
        fail(f"{exc}\n{exc.stderr[-2000:]}".rstrip())
    except (OSError, UnicodeError) as exc:
        fail(str(exc))
    for e in errors:
        print("FAIL: " + e)
    if errors:
        print("test_embed_spirv: %d failure(s)" % len(errors))
        return 1
    print("test_embed_spirv: OK, " + what)
    return 0


if __name__ == "__main__":
    sys.exit(main())
