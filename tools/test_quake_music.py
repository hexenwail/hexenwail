#!/usr/bin/env python3
"""Quake maps play Quake's CD track (#1212).

Quake names a map's music with the worldspawn "sounds" key, and Ironwail
sends it as svc_cdtrack (Quake/sv_main.c SV_SendServerinfo) and plays
music/trackNN.* through BGM_PlayCDtrack (Quake/bgmusic.c).  Hexen II names
its music with "CD" and "MIDI", so a Quake map in any Quake mode played
nothing.  This pins, without game data:

  - ED_ParseEdict: the worldspawn of a map from the Quake PAK (path_id 0)
    turns "sounds" into sv.cd_track, does not swallow the key (Quake's progs
    still read it), and leaves Hexen II maps and HexenWorld alone;
  - BGM_PlayTrack: a Quake map in a Quake mode takes BGM_PlayQuakeTrack,
    before Hexen II's remaps, campaign folders and music packs, and asks for
    quake/music/trackNN.<ext>, never data1's music/trackNN of Hexen II;
  - quakefs.rs: that private name is resolved only with a Quake PAK mounted,
    never for a paks-only lookup, in the Quake mode's gamedir (userdir, then
    install) and then the mounted PAK's own folder;
  - fs_quake_music_leaf, compiled with rustc: only quake/music/<one plain
    file name> is accepted, so the name can never reach outside music/.

Every check is run against mutants of the sources too, and each mutant must
be caught.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "edict": ROOT / "engine/h2shared/pr_edict.c",
    "bgm": ROOT / "engine/h2shared/bgmusic.c",
    "rs": ROOT / "engine/rust/src/quakefs.rs",
}

RUST_MAIN = r"""
fn main() {
    let ok: &[(&[u8], Option<&[u8]>)] = &[
        (b"quake/music/track06.ogg", Some(b"track06.ogg")),
        (b"QUAKE/Music/track02.mp3", Some(b"track02.mp3")),
        (b"quake/music/", None),
        (b"quake/music", None),
        (b"music/track06.ogg", None),
        (b"quake/music/../progs.dat", None),
        (b"quake/music/sub/track06.ogg", None),
        (b"quake/music/..", None),
        (b"quake/music/.hidden", None),
        (b"quake/music/a\\b.ogg", None),
        (b"quake/music/c:track.ogg", None),
        (b"xquake/music/track06.ogg", None),
    ];
    let mut bad = 0;
    for (name, want) in ok {
        if fs_quake_music_leaf(name) != *want {
            println!("FAIL: fs_quake_music_leaf({:?})", String::from_utf8_lossy(name));
            bad += 1;
        }
    }
    std::process::exit(if bad == 0 { 0 } else { 1 });
}
"""


def function(text, signature):
    m = re.search(re.escape(signature) + r"[^{;]*\{", text)
    if not m:
        return None
    end = text.find("\n}\n", m.start())
    return text[m.start():end + 3] if end >= 0 else None


def run_leaf(rs, td):
    fn = function(rs, "fn fs_quake_music_leaf(name: &[u8]) -> Option<&[u8]>")
    if not fn:
        return "fs_quake_music_leaf not found"
    src = Path(td) / "leaf.rs"
    exe = Path(td) / "leaf"
    src.write_text("#![allow(dead_code)]\n" + fn + RUST_MAIN)
    r = subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "-o", str(exe), str(src)],
                       capture_output=True, text=True)
    if r.returncode:
        return "rustc failed:\n" + r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return (r.stdout or "leaf check failed") if r.returncode else None


def check_sources(s):
    edict, bgm, rs = s["edict"], s["bgm"], s["rs"]
    parse = function(edict, "const char *ED_ParseEdict (const char *data, edict_t *ent)")
    if not parse:
        return "ED_ParseEdict not found"
    want = ('#ifndef H2W\n'
            '\t\t/* Quake\'s worldspawn names its CD track with "sounds"')
    if want not in parse:
        return "ED_ParseEdict: the Quake CD track block is missing or not HexenWorld-fenced"
    block = parse[parse.index(want):]
    block = block[:block.index("#endif")]
    cond = ('if (ent == sv.edicts && sv.worldmodel && sv.worldmodel->path_id == 0 &&\n'
            '\t\t    !strcmp (keyname, "sounds"))\n'
            '\t\t\tsv.cd_track = (byte)atoi(com_token);\n')
    if cond not in block:
        return "ED_ParseEdict: only a Quake map's worldspawn \"sounds\" sets sv.cd_track"
    if "continue" in block:
        return "ED_ParseEdict: the sounds key must still reach the progs"
    if parse.index('q_strcasecmp(keyname,"CD")') > parse.index(want):
        return "ED_ParseEdict: the Quake block belongs after the CD key"

    track = function(bgm, "static qboolean BGM_PlayTrack (byte track, qboolean looping, qboolean allow_disc, qboolean pack_only)")
    if not track:
        return "BGM_PlayTrack not found"
    gate = ("\tif (cl.worldmodel && cl.worldmodel->path_id == 0 && FS_QuakeMode () != FS_QUAKE_NONE)\n"
            "\t\treturn BGM_PlayQuakeTrack (track, looping, allow_disc);\n")
    if gate not in track:
        return "BGM_PlayTrack: a Quake map in a Quake mode must take BGM_PlayQuakeTrack"
    if track.index(gate) > track.index("bgm_remap_names[track]"):
        return "BGM_PlayTrack: Quake's track comes before Hexen II's remaps"
    quake = function(bgm, "static qboolean BGM_PlayQuakeTrack (byte track, qboolean looping, qboolean allow_disc)")
    if not quake:
        return "BGM_PlayQuakeTrack not found"
    if '"quake/music/track%02d.%s"' not in quake or '"%s/track%02d' in quake:
        return "BGM_PlayQuakeTrack must ask for the private quake/music name only"
    if "if (allow_disc && CDAudio_Play(track, looping) == 0)" not in quake:
        return "BGM_PlayQuakeTrack: CD ONLY tries the disc first"

    internal = function(rs, "unsafe fn fs_open_file_internal(")
    if not internal or ("if paks_only == 0 && FS_QUAKE_MODE != FS_QUAKE_NONE {\n"
                        "        let found = fs_quake_music_open(filename, file, path_id);") not in internal:
        return "fs_open_file_internal: the Quake music name resolves only with a Quake PAK, never paks-only"
    opener = function(rs, "unsafe fn fs_quake_music_open(")
    if not opener:
        return "fs_quake_music_open not found"
    order = ("if mode_dir { (&raw const FS_USERDIR).cast::<c_char>() } else { core::ptr::null() },\n"
             "        if mode_dir { (&raw const FS_GAMEDIR).cast::<c_char>() } else { core::ptr::null() },\n"
             "        quakedir.as_ptr(),")
    if order not in opener:
        return "fs_quake_music_open: the mode's gamedir (userdir, install) first, then Quake's id1"
    if "FS_QuakeModeForGame((&raw const fs_gamedir_nopath).cast::<c_char>()) != FS_QUAKE_NONE" not in opener:
        return "fs_quake_music_open: only a Quake mode's own gamedir is searched, never data1"
    if "fs_quake_music_leaf(name)" not in opener:
        return "fs_quake_music_open must validate the name"
    return None


def check(s, td):
    return check_sources(s) or run_leaf(s["rs"], td)


MUTANTS = [
    ("edict", "sv.worldmodel->path_id == 0 &&\n\t\t    !strcmp (keyname, \"sounds\"))",
     "sv.worldmodel->path_id >= 0 &&\n\t\t    !strcmp (keyname, \"sounds\"))"),
    ("edict", "if (ent == sv.edicts && sv.worldmodel &&", "if (sv.worldmodel &&"),
    ("edict", "\t\t\tsv.cd_track = (byte)atoi(com_token);\n#endif",
     "\t\t{\n\t\t\tsv.cd_track = (byte)atoi(com_token);\n\t\t\tcontinue;\n\t\t}\n#endif"),
    ("bgm", "\tif (cl.worldmodel && cl.worldmodel->path_id == 0 && FS_QuakeMode () != FS_QUAKE_NONE)\n",
     "\tif (cl.worldmodel && FS_QuakeMode () != FS_QUAKE_NONE)\n"),
    ("bgm", '"quake/music/track%02d.%s"', '"music/track%02d.%s"'),
    ("rs", "if paks_only == 0 && FS_QUAKE_MODE != FS_QUAKE_NONE {", "if FS_QUAKE_MODE != FS_QUAKE_NONE {"),
    ("rs", "!= FS_QUAKE_NONE;\n    let dirs", "== FS_QUAKE_NONE;\n    let dirs"),
    ("rs", "if leaf[0] == b'.' || leaf.iter().any(|&c| c == b'/' ||", "if leaf.iter().any(|&c| c == b'/' ||"),
    ("rs", "|| c == b':') {", ") {"),
    ("rs", "!name[..PREFIX.len()].eq_ignore_ascii_case(PREFIX)", "!name.starts_with(b\"quake/\")"),
]


def main():
    srcs = {k: p.read_text() for k, p in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = check(srcs, td)
        if err:
            print("FAIL:", err)
            return 1
        for which, old, new in MUTANTS:
            if old not in srcs[which]:
                print(f"FAIL: mutant anchor missing in {which}: {old!r}")
                return 1
            mutant = dict(srcs)
            mutant[which] = srcs[which].replace(old, new, 1)
            if not check(mutant, td):
                print(f"FAIL: mutant not caught in {which}: {old!r} -> {new!r}")
                return 1
    print(f"PASS Quake maps play Quake's CD track (#1212): {len(MUTANTS)} mutants caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
