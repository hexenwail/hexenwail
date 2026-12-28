#!/usr/bin/env python3
"""Diff the cvar and command inventories of Hexenwail against Ironwail.

The 2026-08-31 structural audit (history/ARE_WE_IRONWAIL_YET.md) diffed
inventories by hand and threw the script away; the 2026-12-18 drift audit
needed the same diff again, plus the per-name default and archive-flag
comparison that a name diff alone misses.  This is that diff, kept.

    python3 tools/ironwail_inventory.py --ironwail ../ironwail
    python3 tools/ironwail_inventory.py --ironwail ../ironwail --json out.json

Ironwail is read BY REF (default origin/master), never from its worktree:
the sibling checkout's HEAD is a Hexen II fork (see AGENTS.md, "Reading
Ironwail").  Our side is read from the working tree of this repository,
C and Rust both, test harnesses excluded.

Report sections:
  default drift   names both register, whose default string differs
  archive drift   names both register, CVAR_ARCHIVE on one side only
  ironwail-only   names only Ironwail registers, split by whether the
                  scorecard already mentions them (a mention is how a
                  name is recorded as N/A, declined or renamed)
  unregistered    our cvar_t declarations no Cvar_RegisterVariable reaches
"""

import argparse
import functools
import json
import os
import re
import subprocess
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                     os.pardir))
SCORECARD = os.path.join(ROOT, "history", "ARE_WE_IRONWAIL_YET.md")

# Paths on our side that are test fixtures, not the engine.
OURS_EXCLUDE = re.compile(r"(^|/)tests?/|_test\.c$|/harness")

CVAR_DECL = re.compile(r"\bcvar_t\s+(\w+)\s*=\s*\{", re.S)
C_CMD = re.compile(r"\bCmd_AddCommand\w*\s*\(\s*\"([^\"]+)\"")
RUST_CMD = re.compile(r"\bCmd_AddCommand\w*\s*\(\s*c\"([^\"]+)\"")
RUST_CVAR = re.compile(
    r"static\s+mut\s+(\w+)\s*:\s*CvarC\s*=\s*CvarC\s*\{(.*?)\};", re.S)
RUST_CVAR_NEW = re.compile(
    r'((?:#\[[^\]\n]+\]\s*)*)(?:pub\s+)?'
    r'static\s+mut\s+(\w+)\s*:\s*CvarC\s*=\s*CvarC::new\(\s*'
    r'c"([^"\\]*)"\s*,\s*c"((?:[^"\\]|\\.)*)"\s*,\s*([^,)]+),?\s*\)\s*;')
ALIAS = re.compile(r"\bCvar_RegisterAlias\s*\(\s*&\s*(\w+)\s*,\s*&\s*(\w+)")
DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+(\"[^\"\n]*\"|-?[\d.]+)[ \t]*(?:/[/*].*)?$",
                    re.M)
MACRO = re.compile(r"^<(?:STRINGIFY|QS_STRINGIFY|STR)?\(?\s*(\w+)\s*\)?>$")
SERVER_PATH = re.compile(r"/server/|\[SERVERONLY\]")
DRIFT_SECTION = "Default and archive drift"
STRING = re.compile(r"\"((?:[^\"\\]|\\.)*)\"")


TOKEN = re.compile(r"//[^\n]*|/\*.*?(?:\*/|\Z)|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'",
                   re.S)


def strip_c_comments(text):
    """Comments out, strings and character literals kept whole, so neither a
    "//" inside a string nor a '"' character starts something it should not.
    A block comment leaves its newlines behind to keep line structure."""
    def repl(m):
        t = m.group(0)
        if t.startswith("//"):
            return ""
        if t.startswith("/*"):
            return "\n" * t.count("\n")
        return t
    return TOKEN.sub(repl, text)


def split_top(body):
    """Split an initializer body on commas outside strings and parens."""
    parts, depth, cur, i = [], 0, [], 0
    while i < len(body):
        c = body[i]
        if c == '"':
            j = i + 1
            while j < len(body) and body[j] != '"':
                j += 2 if body[j] == "\\" else 1
            cur.append(body[i:j + 1])
            i = j + 1
            continue
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        if c == "," and depth == 0:
            parts.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        i += 1
    if "".join(cur).strip():
        parts.append("".join(cur).strip())
    return parts


def literal(expr):
    """A C string expression's value; adjacent literals concatenate.
    Anything that is not purely literals (a macro) comes back verbatim
    in angle brackets so the report shows it was not evaluated."""
    if expr is None:
        return None
    pieces = STRING.findall(expr)
    rest = STRING.sub("", expr).strip()
    if pieces and not rest:
        return "".join(pieces)
    return "<%s>" % expr.strip()


def serveronly_offsets(text):
    """Character ranges compiled only into a dedicated server: the arm of an
    `#if defined(SERVERONLY)` / `#ifdef SERVERONLY` before its #else."""
    ranges, stack, pos = [], [], 0
    for line in text.split("\n"):
        d = re.match(r"\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)", line)
        if d:
            kind, cond = d.group(1), d.group(2)
            if kind in ("if", "ifdef"):
                positive = (re.search(r"\bSERVERONLY\b", cond) is not None
                            and "!" not in cond and kind != "ifndef")
                stack.append([positive, pos])
            elif kind == "ifndef":
                stack.append([False, pos])
            elif kind in ("else", "elif") and stack:
                if stack[-1][0]:
                    ranges.append((stack[-1][1], pos))
                stack[-1][0] = False
            elif kind == "endif" and stack:
                top = stack.pop()
                if top[0]:
                    ranges.append((top[1], pos))
        pos += len(line) + 1
    return ranges


def parse_c_cvars(text, path):
    """[(var, name, default, archive, path)] for every cvar_t initializer.
    A declaration only a dedicated server compiles gets `path` suffixed
    with ' [SERVERONLY]' so the comparison can set it aside."""
    if "cvar_t" not in text:
        return []
    text = strip_c_comments(text)
    server = serveronly_offsets(text) if "SERVERONLY" in text else []
    found = []
    for m in CVAR_DECL.finditer(text):
        depth, j = 1, m.end()
        while j < len(text) and depth:
            if text[j] == '"':
                k = j + 1
                while k < len(text) and text[k] != '"':
                    k += 2 if text[k] == "\\" else 1
                j = k + 1
                continue
            depth += {"{": 1, "}": -1}.get(text[j], 0)
            j += 1
        fields = split_top(text[m.end():j - 1])
        if not fields or not fields[0].startswith('"'):
            continue
        name = literal(fields[0])
        default = literal(fields[1]) if len(fields) > 1 else ""
        flags = fields[2] if len(fields) > 2 else ""
        tag = " [SERVERONLY]" if any(a <= m.start() < b for a, b in server) else ""
        found.append((m.group(1), name, default,
                      bool(re.search(r"\bCVAR_ARCHIVE\b", flags)), path + tag))
    return found


def parse_rust_cvars(text, path):
    found = []
    for m in RUST_CVAR.finditer(text):
        body = m.group(2)
        name = re.search(r"\bname\s*:\s*c\"([^\"]*)\"", body)
        default = re.search(r"\bstring\s*:\s*c\"([^\"]*)\"", body)
        flags = re.search(r"\bflags\s*:\s*([^,]*)", body)
        if not name:
            continue
        found.append((m.group(1), name.group(1),
                      default.group(1) if default else "",
                      bool(flags and "ARCHIVE" in flags.group(1)), path))
    for attrs, var, name, default, flags in RUST_CVAR_NEW.findall(text):
        server = re.search(r'#\[cfg\(\s*feature\s*=\s*"(?:h2ded|hwsv)_target"\s*\)\]', attrs)
        archived = bool(re.search(r"\bCVAR_ARCHIVE\b", flags))
        if flags.strip().isdigit():
            archived = bool(int(flags) & 1)
        found.append((var, name, default, archived, path + (" [SERVERONLY]" if server else "")))
    return found


def parse_commands(text, rust=False):
    if rust:
        return RUST_CMD.findall(text)
    return C_CMD.findall(strip_c_comments(text))


def registered_vars(text, rust=False):
    # Rust registers either a static (`&raw mut X`) or a pointer the C side
    # filled into a table (`f.sv_aim`, `g.sv_aim`), whose field is named for
    # the C variable.  An alias's own cvar_t is registered by Cvar_RegisterAlias.
    # Rust table fields are lower-cased (damageScale -> damagescale), and a
    # run of them can be registered by looping over an array literal.
    if rust:
        regs = set(re.findall(
            r"Cvar_RegisterVariable\s*\(\s*(?:&raw\s+mut\s+|\w+\.)?(\w+)", text))
        for m in re.finditer(r"for\s+(\w+)\s+in\s+\[(.*?)\]\s*\{([^{}]*)\}",
                             text, re.S):
            if re.search(r"Cvar_RegisterVariable\s*\(\s*%s\s*\)" % m.group(1),
                         m.group(3)):
                regs |= set(re.findall(r"\b\w+\.(\w+)", m.group(2)))
        return {r.lower() for r in regs}
    return set(re.findall(
        r"Cvar_Register(?:Variable|Alias)\w*\s*\(\s*&\s*(\w+)", text))


def git(cwd, *args):
    return subprocess.run(("git", "-C", cwd) + args, check=True,
                          capture_output=True, text=True).stdout


def ironwail_files(repo, ref):
    names = git(repo, "ls-tree", "-r", "--name-only", ref, "--", "Quake").split()
    for path in names:
        if path.endswith((".c", ".h", ".inc", ".cpp")):
            yield path, git(repo, "show", "%s:%s" % (ref, path))


def our_files(root):
    names = git(root, "ls-files", "--", "engine").split("\n")
    for path in names:
        if not path.endswith((".c", ".h", ".inc", ".rs")) or OURS_EXCLUDE.search(path):
            continue
        if not os.path.isfile(os.path.join(root, path)):
            continue  # tracked deletion in the working tree
        with open(os.path.join(root, path), encoding="utf-8",
                  errors="replace") as f:
            yield path, f.read()


@functools.lru_cache(maxsize=None)
def scan_file(path, text):
    """Everything inventory() needs from one file.  Cached on the text, so a
    caller re-running the inventory with one file mutated re-reads only it."""
    rust = path.endswith(".rs")
    found = (parse_rust_cvars if rust else parse_c_cvars)(text, path)
    defines = [] if rust else DEFINE.findall(text)
    return (tuple(found), frozenset(registered_vars(text, rust)),
            tuple(parse_commands(text, rust)), tuple(ALIAS.findall(text)),
            tuple(defines))


def inventory(files):
    """{'cvars': {name: [decl...]}, 'cmds': {name: [path...]},
    'unregistered': [decl...]}"""
    cvars, cmds, regs, decls, aliases, defines = {}, {}, set(), [], [], {}
    for path, text in files:
        found, file_regs, file_cmds, file_aliases, file_defines = scan_file(path, text)
        for k, v in file_defines:
            defines.setdefault(k, v.strip('"'))
        decls.extend(found)
        regs |= file_regs
        for c in file_cmds:
            cmds.setdefault(c, []).append(path)
        aliases += [(path, a, t) for a, t in file_aliases]
    # An alias cvar_t's own default and flags are never used: reads and
    # writes go to its target, and the config saves the target's name.
    by_var = {}
    for d in decls:
        by_var.setdefault(d[0], []).append(d)
    target_of = {}
    for path, a, t in aliases:
        cands = by_var.get(t, [])
        same_file = [d for d in cands if d[4] == path]
        if same_file or cands:
            target_of[(path, a)] = (same_file or cands)[0]
    for var, name, default, archive, path in decls:
        m = MACRO.match(default or "")
        if m and m.group(1) in defines:      # STRINGIFY(SND_DEFAULT_SPEED)
            default = defines[m.group(1)]
        entry = {"var": var, "default": default, "archive": archive, "path": path}
        tgt = target_of.get((path, var))
        if tgt:
            entry.update(default=tgt[2], archive=tgt[3], alias_of=tgt[1])
        cvars.setdefault(name, []).append(entry)
    # A Rust table may also drop the C prefix (sv_spectalk -> f.spectalk).
    def reached(var):
        v = var.lower()
        return var in regs or v in regs or any(v.endswith("_" + r) for r in regs)
    unreg = [d for d in decls if not reached(d[0])]
    return {"cvars": cvars, "cmds": cmds, "unregistered": unreg}


def canon(value):
    """'1.0' and '1' are the same default; 'auto' and '0' are not."""
    try:
        return repr(float(value))
    except (TypeError, ValueError):
        return value


def mentioned(name, doc):
    return re.search(r"(?<![\w])%s(?![\w])" % re.escape(name), doc) is not None


def section(doc, title):
    """The text of one `## title` section of the scorecard, or ''."""
    m = re.search(r"^## %s\b.*?(?=^## |\Z)" % re.escape(title), doc, re.M | re.S)
    return m.group(0) if m else ""


def compare(iw, ours, doc):
    shared = sorted(set(iw["cvars"]) & set(ours["cvars"]))
    default_drift, archive_drift = [], []
    for name in shared:
        theirs = iw["cvars"][name][0]
        # A dedicated server's copy is compared only when there is no other:
        # Ironwail is a client, and a server never writes config.cfg.
        mine = ([d for d in ours["cvars"][name] if not SERVER_PATH.search(d["path"])]
                or ours["cvars"][name])
        defaults = {canon(d["default"]) for d in mine}
        if defaults != {canon(theirs["default"])}:
            default_drift.append({"name": name, "ironwail": theirs["default"],
                                  "ours": [(d["default"], d["path"]) for d in mine]})
        archives = {d["archive"] for d in mine}
        if archives != {theirs["archive"]}:
            archive_drift.append({"name": name, "ironwail": theirs["archive"],
                                  "ours": [(d["archive"], d["path"]) for d in mine]})
    iw_only_cvars = sorted(set(iw["cvars"]) - set(ours["cvars"]) - set(ours["cmds"]))
    iw_only_cmds = sorted(set(iw["cmds"]) - set(ours["cmds"]) - set(ours["cvars"]))
    split = lambda names: {
        "in_scorecard": [n for n in names if mentioned(n, doc)],
        "not_in_scorecard": [n for n in names if not mentioned(n, doc)]}
    recorded = section(doc, DRIFT_SECTION)
    unrecorded = sorted({d["name"] for d in default_drift + archive_drift
                         if not mentioned(d["name"], recorded)})
    return {
        "unrecorded_drift": unrecorded,
        "counts": {
            "ironwail_cvars": len(iw["cvars"]), "ironwail_cmds": len(iw["cmds"]),
            "our_cvars": len(ours["cvars"]), "our_cmds": len(ours["cmds"]),
            "shared_cvars": len(shared),
            "shared_cmds": len(set(iw["cmds"]) & set(ours["cmds"])),
        },
        "default_drift": default_drift,
        "archive_drift": archive_drift,
        "ironwail_only_cvars": split(iw_only_cvars),
        "ironwail_only_cmds": split(iw_only_cmds),
        "unregistered": [{"var": d[0], "name": d[1], "path": d[4]}
                         for d in ours["unregistered"]],
    }


def render(result):
    out = []
    c = result["counts"]
    out.append("Ironwail: %(ironwail_cvars)d cvars, %(ironwail_cmds)d commands" % c)
    out.append("Ours:     %(our_cvars)d cvars, %(our_cmds)d commands" % c)
    out.append("Shared:   %(shared_cvars)d cvars, %(shared_cmds)d commands" % c)
    out.append("\n== default drift (%d) ==" % len(result["default_drift"]))
    for d in result["default_drift"]:
        ours = "; ".join("%r %s" % o for o in d["ours"])
        out.append("  %-28s ironwail %-10r ours %s" % (d["name"], d["ironwail"], ours))
    out.append("\n== archive drift (%d) ==" % len(result["archive_drift"]))
    for d in result["archive_drift"]:
        ours = "; ".join("%s %s" % o for o in d["ours"])
        out.append("  %-28s ironwail %-5s ours %s" % (d["name"], d["ironwail"], ours))
    for kind in ("cvars", "cmds"):
        s = result["ironwail_only_" + kind]
        out.append("\n== ironwail-only %s not in scorecard (%d) ==" %
                   (kind, len(s["not_in_scorecard"])))
        out.extend("  " + n for n in s["not_in_scorecard"])
        out.append("== ironwail-only %s already in scorecard (%d) ==" %
                   (kind, len(s["in_scorecard"])))
        out.append("  " + " ".join(s["in_scorecard"]))
    out.append("\n== drift not recorded under '## %s' (%d) ==" %
               (DRIFT_SECTION, len(result["unrecorded_drift"])))
    out.extend("  " + n for n in result["unrecorded_drift"])
    out.append("\n== our cvars declared but never registered (%d) ==" %
               len(result["unregistered"]))
    for d in result["unregistered"]:
        out.append("  %-28s %s (%s)" % (d["name"], d["path"], d["var"]))
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ironwail", required=True, help="Ironwail git checkout")
    ap.add_argument("--ref", default="origin/master")
    ap.add_argument("--ours", default=ROOT)
    ap.add_argument("--scorecard", default=SCORECARD)
    ap.add_argument("--json", help="also write the full result here")
    ap.add_argument("--strict", action="store_true",
                    help="exit 1 on drift the scorecard does not record, an "
                         "Ironwail-only name it never mentions, or an "
                         "unregistered cvar")
    args = ap.parse_args()

    iw = inventory(ironwail_files(args.ironwail, args.ref))
    ours = inventory(our_files(args.ours))
    with open(args.scorecard, encoding="utf-8") as f:
        doc = f.read()
    result = compare(iw, ours, doc)
    result["ironwail_ref"] = git(args.ironwail, "rev-parse", "--short=8",
                                 args.ref).strip()
    print("Ironwail %s" % result["ironwail_ref"])
    print(render(result))
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=1)
    if args.strict and (result["unrecorded_drift"] or result["unregistered"]
                        or result["ironwail_only_cvars"]["not_in_scorecard"]
                        or result["ironwail_only_cmds"]["not_in_scorecard"]):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
