#!/usr/bin/env python3
"""Quake fixtures that Hexen II's code plays another way (#1228..#1231).

Both crossover modes run Hexen II's doors, trains and triggers on Quake's
maps.  Where Hexen II's code differs from Quake's on what the player sees
or hears, the engine does what Quake did, from ED_QuakeFixtureCall in
engine/h2shared/pr_edict.c, called from pr_exec.c's OP_CALL:

  - door_fire: a key door opening plays Quake's key sound for the map's
    worldtype (#1228);
  - train_wait: a train stopping at a "wait -1" corner plays its stop
    sound (#1229);
  - multi_trigger: a trigger that fires once is removed 0.1 s later
    (#1230), and quake-cross's trigger_setskill sets the skill (#1231).

quake-cross also gives the start map's trigger_onlyregistered the Quake
maps mode's gate, read from FS_QuakeRegistered (#1231), which beeps the
toucher as Quake's does.  And quake-cross keeps Quake's message text
(#1239): Hexen II's message is a strings.txt number, so the text goes
through ED_QuakeMapString as in the Quake maps mode (a Quake "\\n" as
'@', Hexen II's centerprint line break), worldspawn's becomes
the level name, and a key door names the missing key by the world's look,
in both modes, sounding Quake's try sound as it does.

The key sounds are Quake's files in both modes (#1247): the Quake maps
mode mounts exactly these sounds from the Quake PAK (quakefs.rs
FS_QUAKE_MAPS_SOUNDS), which must be the files pr_edict.c plays.  And a
sigil's puzzle piece on a Quake map centerprints Quake's "You got the
rune!" in place of Hexen II's sprints, in both modes.  Where a map
fixture prints its message, Hexen II's misc/comm.wav beep on the player
is Quake's misc/talk.wav on Quake's channel, the unregistered gate beeps
once, and counter_use's beep, which Quake does not make, is skipped
(#1255).

The crossover harness (tools/crossover_trace) proves the behaviour against
pure Quake with a Quake PAK.  This pins, with no game data:

  - the hook is called from OP_CALL, only in Hexen II's server (!H2W),
    only while qm_fixture_calls is set, and that is set only on a Quake
    map (path_id 0) under quake-cross or the Quake maps mode, never under
    Quake's own progs and never on a Hexen II map;
  - the hooked functions are looked up among Hexen II's functions, not the
    appended Quake ones of the same name;
  - Quake's key sounds by worldtype (doors.qc: 0 medieval, 1 metal,
    2 base) and Quake's train and trigger rules (-1 sounds, 0.1 s);
  - the Hexen II gamecode the hook makes up for still behaves as assumed
    (h2 and portals): door_fire has no key sound, train_wait stops at -1
    in silence, multi_trigger keeps a fired once-trigger with nextthink
    -1, and trigger_multiple exists to stand in for trigger_setskill.
    If any changes, the engine would play a sound twice or remove what
    Hexen II now removes itself, so this fails first;
  - the registered gate reads FS_QuakeRegistered.

Every check also runs against mutants of the sources, each of which must
be caught.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
EDICT = "engine/h2shared/pr_edict.c"
QUAKEFS = "engine/rust/src/quakefs.rs"
EXEC = "engine/h2shared/pr_exec.c"
GAMECODE = ("gamecode/hc/h2", "gamecode/hc/portals")


def func_body(src, name):
    m = re.search(r"^[\w \t*]*\b%s \([^)]*\)\n\{\n(.*?)^\}" % re.escape(name), src, re.S | re.M)
    return m.group(1) if m else ""


def qc_body(src, name):
    m = re.search(r"^void\s*(\(\)\s*%s\s*=|%s\s*\(\s*(void)?\s*\))\s*\n?\{(.*?)^\}" % (name, name), src, re.S | re.M)
    return re.sub(r"//[^\n]*", "", m.group(3)) if m else ""


def guarded(src, needle):
    """needle is under #ifndef H2W (the nearest open conditional)."""
    i = src.find(needle)
    if i < 0:
        return False
    depth = 0
    for line in reversed(src[:i].splitlines()):
        s = line.strip()
        if s.startswith("#endif"):
            depth += 1
        elif s.startswith("#if"):
            if depth == 0:
                return s.startswith("#ifndef H2W")
            depth -= 1
    return False


def checks(src):
    """src: {path: text} -> failures."""
    fails = []

    def check(cond, what):
        if not cond:
            fails.append(what)

    ed, ex = src[EDICT], src[EXEC]
    check(re.search(r"if \(qm_fixture_calls && ED_QuakeFixtureCall \(a->function\) &&\s*"
                    r"newf->first_statement < 0\)\s*break;", ex),
          "OP_CALL does not call ED_QuakeFixtureCall while qm_fixture_calls, or skips more than a builtin")
    check(guarded(ex, "ED_QuakeFixtureCall (a->function)"), "the OP_CALL hook is not under #ifndef H2W")

    load = func_body(ed, "ED_QuakeFixturesLoading")
    gate = load.split("qm_door_fire =")[0]
    check("qm_fixture_calls = false;" in gate, "loading does not clear qm_fixture_calls first")
    check("path_id != 0" in gate, "the hooks are not limited to Quake maps (path_id 0)")
    check("crc == 5927" in gate, "the hooks are not off under Quake's own progs")
    check("progs != pr_cross_image && !ED_QuakeMapMode ()" in gate,
          "the hooks are not limited to quake-cross and the Quake maps mode")
    check(load.rstrip().endswith("qm_fixture_calls = true;"), "qm_fixture_calls is not set last")
    for name in ("door_fire", "train_wait", "multi_trigger", "SUB_Null", "SUB_Remove"):
        check('ED_FindH2Function ("%s")' % name in load, "%s is not looked up among Hexen II's functions" % name)
    find = func_body(ed, "ED_FindH2Function")
    check("progs == pr_cross_image ? pr_cross_first" in find,
          "ED_FindH2Function would find the appended Quake function")
    check(re.search(r"ED_QuakeMapLoading \(\);\s*ED_QuakeFixturesLoading \(\);", ed),
          "ED_LoadFromFile does not set the hooks up before the first entity")

    keys = re.findall(r'QUAKE_SOUND_PREFIX "(doors/\w+\.wav)"', func_body(ed, "ED_QuakeKeySound"))
    check(keys == ["doors/meduse.wav", "doors/runeuse.wav", "doors/baseuse.wav"],
          "key sounds by worldtype are not Quake's (medieval, metal, base): %s" % keys)
    check(re.search(r'path_id == 0 &&\s*!strcmp \(keyname, "worldtype"\)\)\s*qm_worldtype = atoi', ed),
          "the worldspawn's worldtype is not read")

    call = func_body(ed, "ED_QuakeFixtureCall")
    door = call.split("fnum == qm_train_wait")[0]
    check("ED_QuakeKeyDoor (self)" in door and "ED_QuakeKeySound ()" in door,
          "door_fire does not play the key sound of a key door")
    key = func_body(ed, "ED_QuakeKeyDoor")
    check('"puzzle_piece_1"' in key and '"puzzle_piece_2"' in key and "e->v.enemy" in key,
          "a key door is not found through its linked doors' puzzle pieces")
    train = call.split("fnum == qm_train_wait")[1].split("else\n")[0] if "fnum == qm_train_wait" in call else ""
    check("v->_float == -1" in train and 'ED_HasString (self, "noise")' in train,
          "train_wait does not sound the stop at wait -1")
    check("decap->_float != 2" in train, "an inactive train (decap 2) sounds its stop")
    trig = call.split("fnum == qm_train_wait")[-1]
    check("qm_fired[n] = *sv_globals.time" in trig, "multi_trigger's time is not kept")
    check('Cvar_Set ("skill", PR_GetString (self->v.netname))' in trig and '"trigger_setskill"' in trig,
          "trigger_setskill does not set the skill")
    frame = func_body(ed, "SV_QuakeTeleportGates")
    check("ent->v.nextthink == -1" in frame and "ent->v.touch == qm_sub_null" in frame and
          "ent->v.think == qm_sub_null" in frame and "ent->v.use == qm_sub_null" in frame,
          "a fired once-trigger is not recognised by Hexen II's leftovers")
    check("ent->v.think = qm_sub_remove;" in frame and "ent->v.nextthink = t + 0.1;" in frame,
          "a fired once-trigger is not removed 0.1 s after it fired")

    tr = func_body(ed, "ED_TranslateQuakeSpawn").split("if (ed_qkeys.active)")[0]
    check('"trigger_setskill"' in tr and "ent->v.netname = ED_NewString (ed_qkeys.message);" in tr,
          "quake-cross does not keep trigger_setskill's skill")
    check('"trigger_onlyregistered"' in tr and "ED_QuakeOnlyRegistered (ent);" in tr,
          "quake-cross does not gate trigger_onlyregistered")
    check(re.search(r'progs == pr_cross_image && qm_fixture_calls &&\s*!strcmp \(PR_GetString\(ent->v.classname\), '
                    r'"trigger_setskill"\)\)\s*func = ED_FindFunction \("trigger_multiple"\);', ed),
          "quake-cross's trigger_setskill does not spawn as Hexen II's trigger_multiple")
    check(re.search(r"qm_fixture_calls && progs == pr_cross_image && !strcmp \(keyname, \"message\"\)", ed),
          "quake-cross does not keep a Quake message's text")
    cross = tr.split("if (progs == pr_cross_image)")[1] if "if (progs == pr_cross_image)" in tr else ""
    head = cross.split("ED_QuakeMover (ent, name);")[0]
    check("ent->v.message = ed_qkeys.message[0] ? ED_QuakeMapString (ed_qkeys.message) : 0;" in head,
          "quake-cross does not carry Quake's message text (#1239)")
    check("ent == sv.edicts" in head and "ent->v.netname = ED_NewString (ed_qkeys.message);" in head,
          "quake-cross does not make worldspawn's message the level name")
    ms = func_body(ed, "ED_QuakeMapString")
    check("if (text[i] == '\\\\' && text[i + 1] == 'n')\n\t\t{\n\t\t\tbuf[j++] = '@';" in ms,
          "a Quake \\n is not Hexen II's centerprint line break '@'")
    km = func_body(ed, "ED_QuakeKeyMessage")
    check('{ "key", "runekey", "keycard" }' in km and '(flags & 16) ? "silver" : "gold"' in km and
          '"You need the %s %s"' in km, "a key door's message is not Quake's, by worldtype")
    check(re.search(r"ED_CrossDoor \(ent, flags\);\s*ED_QuakeKeyMessage \(ent, flags\);", ed),
          "ED_QuakeMover does not give key doors their message")
    beep = func_body(ed, "ED_QuakeMessageBeep")
    check("return ED_QuakeMessageBeep (self);" in call and 'qm_sound = ED_FindH2Function ("sound");' in ed,
          "the sound builtin is not hooked (#1255)")
    check('strcmp (G_STRING(OFS_PARM2), "misc/comm.wav")' in beep and
          "NUM_FOR_EDICT (PROG_TO_EDICT (to)) > svs.maxclients" in beep and
          "NUM_FOR_EDICT (self) <= svs.maxclients" in beep,
          "the message beep is not only a map fixture's comm.wav on the player")
    check("!ED_IsQuakeMessage (self->v.message) && !ED_IsQuakeMessage (owner->v.message)" in beep and
          "G_INT(OFS_PARM2) = PR_SetEngineString (ED_QuakeTalkSound ());" in beep,
          "a Quake message does not beep Quake's talk.wav")
    check(re.search(r'"trigger_onlyregistered"\)\)\s*G_FLOAT\(OFS_PARM1\) = 4;', beep),
          "the unregistered gate does not beep once, on CHAN_BODY")
    check(re.search(r'"trigger_counter"\)\)\s*return true;', beep),
          "counter_use's comm.wav, which Quake does not play, is not skipped")
    check("*sv_globals.other" not in call, "the unregistered gate still beeps a second time")
    check("PR_CrossPrecacheSound (ED_QuakeTalkSound ());" in load, "talk.wav is not precached on every Quake map")
    check(re.search(r'qm_fixture_calls &&\s*!strcmp \(PR_GetString\(ent->v.classname\), "trigger_onlyregistered"\)\)'
                    r'\s*func = ED_FindFunction \("trigger_multiple"\);', ed),
          "the unregistered gate does not spawn as Hexen II's trigger_multiple")
    fc = func_body(ed, "ED_QuakeFixtureCall")
    check("fnum == qm_centerprint" in fc and "G_INT(OFS_PARM1) == text" in fc and "ED_QuakeTrySound ()" in fc,
          "a key door tried without its key makes no sound")
    check('qm_centerprint = ED_FindH2Function ("centerprint");' in ed, "the centerprint call is never found")
    played = set()
    for f in ("ED_QuakeKeySound", "ED_QuakeTrySound", "ED_QuakeTalkSound"):
        body = func_body(ed, f)
        check("progs != pr_cross_image" not in body, "%s gives the Quake maps mode another file" % f)
        played |= set(re.findall(r'QUAKE_SOUND_PREFIX "([^"]+)"', body))
    fs = src[QUAKEFS]
    allowed = re.search(r"const FS_QUAKE_MAPS_SOUNDS: \[&\[u8\]; \d+\] = \[(.*?)\];", fs, re.S)
    mounted = set(re.findall(r'b"sound/([^"]+)"', allowed.group(1))) if allowed else set()
    check(len(played) == 7 and played == mounted,
          "the Quake maps mode mounts %s but plays %s" % (sorted(mounted), sorted(played)))
    check("let key_sound = quake == FS_QUAKE_MAPS && FS_QUAKE_MAPS_SOUNDS.contains(&path);" in fs and
          "if !bsp && !key_sound && !(native && (model || sound)) {" in fs,
          "the Quake maps mode does not mount its key sounds, or mounts them in every mode")
    sg = fc.split("if (fnum == qm_sprint || fnum == qm_get_puzzle)")[1].split("else if (fnum == qm_centerprint)")[0] \
        if "if (fnum == qm_sprint || fnum == qm_get_puzzle)" in fc else ""
    check("if (!ED_QuakeSigil (self))" in sg and 'G_INT(OFS_PARM1) = PR_SetEngineString ("");' in sg and
          'ED_QuakeCenterPrint (self, PROG_TO_EDICT (o), "You got the rune!");' in sg,
          "a sigil does not centerprint Quake's message in place of Hexen II's sprints")
    check('qm_sprint = ED_FindH2Function ("sprint");' in ed and
          'qm_get_puzzle = ED_FindH2Function ("GetPuzzle");' in ed, "the sigil's calls are never found")
    sig = func_body(ed, "ED_QuakeSigil")
    check('!strcmp (row->quake, "item_sigil")' in sig and '"puzzle_piece")' in sig,
          "ED_QuakeSigil is not the item_sigil rows' puzzle piece")
    cp = func_body(ed, "ED_QuakeCenterPrint")
    check("svc_centerprint" in cp and "SV_EntTraceCenterprint (self, text);" in cp,
          "the sigil's centerprint is not sent, or not traced")
    check("PR_CrossPrecacheSound (ED_QuakeKeySound ());" in km and "PR_CrossPrecacheSound (ED_QuakeTrySound ());" in km,
          "the key sounds are not precached")
    reg = func_body(ed, "ED_QuakeOnlyRegistered")
    check('ent->v.classname = PR_SetEngineString ("trigger_onlyregistered");' in reg,
          "the unregistered gate loses its name, so the hook cannot find it")
    check("FS_QuakeRegistered ()" in reg and "e2m1" not in reg,
          "the registered gate does not read FS_QuakeRegistered")

    for d in GAMECODE:
        doors, plats, trig = src[d + "/doors.hc"], src[d + "/plats.hc"], src[d + "/triggers.hc"]
        fire = qc_body(doors, "door_fire")
        check(fire and "sound" not in fire, "%s door_fire now plays a sound: the key sound would double" % d)
        wait = qc_body(plats, "train_wait")
        m = re.search(r"else if\s*\(self\.wait\s*==\s*-1\)\s*(.*?)\n", wait)
        check(m and "sound" not in m.group(1) and "nextthink=-1" in m.group(1).replace(" ", ""),
              "%s train_wait no longer stops in silence at -1" % d)
        multi = qc_body(trig, "multi_trigger")
        check(re.search(r"self\.touch\s*=\s*self\.think\s*=\s*self\.use\s*=\s*SUB_Null;\s*self\.nextthink\s*=\s*-1;", multi),
              "%s multi_trigger no longer leaves a fired once-trigger inert" % d)
        check(re.search(r"^void\(\)\s*trigger_multiple\s*=", trig, re.M), "%s has no trigger_multiple" % d)
    return fails


MUTANTS = [
    (EXEC, "if (qm_fixture_calls && ED_QuakeFixtureCall (a->function) &&\n\t\t    newf->first_statement < 0)",
     "if (qm_fixture_calls && ED_QuakeFixtureCall (a->function))"),
    (EDICT, "sv.worldmodel->path_id != 0 || ", ""),
    (EDICT, "!progs || progs->crc == 5927 ||\n\t    (progs != pr_cross_image", "!progs ||\n\t    (progs != pr_cross_image"),
    (EDICT, 'ED_FindH2Function ("train_wait")', 'ED_FindFunction ("train_wait")'),
    (EDICT, "progs == pr_cross_image ? pr_cross_first", "0 ? pr_cross_first"),
    (EDICT, 'QUAKE_SOUND_PREFIX "doors/runeuse.wav",\n\t\tQUAKE_SOUND_PREFIX "doors/baseuse.wav"',
     'QUAKE_SOUND_PREFIX "doors/baseuse.wav",\n\t\tQUAKE_SOUND_PREFIX "doors/runeuse.wav"'),
    (EDICT, "v->_float == -1 &&", "v->_float == -2 &&"),
    (EDICT, "decap->_float != 2", "decap->_float != 3"),
    (EDICT, "ent->v.nextthink = t + 0.1;", "ent->v.nextthink = t + 1;"),
    (EDICT, "ent->v.use == qm_sub_null)", "1)"),
    (EDICT, 'Cvar_Set ("skill", PR_GetString (self->v.netname))', 'Cvar_Set ("skill", "1")'),
    (EDICT, '\tif (FS_QuakeRegistered ())\n\t{', '\tif (FS_FileExists ("maps/e2m1.bsp", NULL))\n\t{'),
    (EDICT, '"puzzle_piece_2")', '"puzzle_piece_3")'),
    (EDICT, "ent->v.message = ed_qkeys.message[0] ? ED_QuakeMapString (ed_qkeys.message) : 0;", ""),
    (EDICT, '{ "key", "runekey", "keycard" }', '{ "key", "key", "key" }'),
    (EDICT, "ED_CrossDoor (ent, flags);\n\t\tED_QuakeKeyMessage (ent, flags);", "ED_CrossDoor (ent, flags);"),
    (EDICT, "G_FLOAT(OFS_PARM1) = 4;	/* CHAN_BODY */", "G_FLOAT(OFS_PARM1) = 2;	/* CHAN_BODY */"),
    (EDICT, '"trigger_counter"))\n\t\treturn true;', '"trigger_counter"))\n\t\treturn false;'),
    (EDICT, "NUM_FOR_EDICT (self) <= svs.maxclients)\n\t\treturn false;", "0)\n\t\treturn false;"),
    (EDICT, "\tPR_CrossPrecacheSound (ED_QuakeTalkSound ());\n\tqm_fixture_calls = true;", "\tqm_fixture_calls = true;"),
    (EDICT, "G_INT(OFS_PARM1) == text", "G_INT(OFS_PARM0) == text"),
    (EDICT, "\t\t\tbuf[j++] = '@';", "\t\t\tbuf[j++] = '\\n';"),
    (QUAKEFS, 'b"sound/doors/runetry.wav",', 'b"sound/doors/runtry.wav",'),
    (QUAKEFS, '    b"sound/misc/talk.wav",\n', ''),
    (EDICT, '\treturn QUAKE_SOUND_PREFIX "misc/talk.wav";', '\treturn "misc/comm.wav";'),
    (QUAKEFS, "let key_sound = quake == FS_QUAKE_MAPS &&", "let key_sound = quake != FS_QUAKE_NONE &&"),
    (EDICT, 'G_INT(OFS_PARM1) = PR_SetEngineString ("");', ";"),
    (EDICT, '(o), "You got the rune!");', '(o), "You got the rune");'),
    (EDICT, '!strcmp (row->quake, "item_sigil")', '!strcmp (row->quake, "item_key1")'),
    (EDICT, '\tif (sv_enttrace_on)\n\t\tSV_EntTraceCenterprint (self, text);\n', ""),
    (EDICT, "\tPR_CrossPrecacheSound (ED_QuakeKeySound ());\n", ""),
    (EDICT, 'ent->v.classname = PR_SetEngineString ("trigger_onlyregistered");',
     'ent->v.classname = PR_SetEngineString ("trigger_multiple");'),
    (EDICT, "ED_QuakeMapLoading ();\n\tED_QuakeFixturesLoading ();", "ED_QuakeMapLoading ();"),
    (EDICT, '"trigger_setskill"))\n\t\t\tfunc = ED_FindFunction ("trigger_multiple");',
     '"trigger_setskill"))\n\t\t\tfunc = ED_FindFunction ("trigger_once");'),
    ("gamecode/hc/h2/doors.hc", "\tself.no_puzzle_msg = 0;\n",
     "\tself.no_puzzle_msg = 0;\n\tsound (self, CHAN_VOICE, self.noise4, 1, ATTN_NORM);\n"),
    ("gamecode/hc/portals/plats.hc", "self.nextthink=-1;", "{self.nextthink=-1;sound (self, CHAN_VOICE, self.noise, 1, ATTN_NORM);}"),
]


def main():
    paths = [EDICT, EXEC, QUAKEFS] + ["%s/%s" % (d, f) for d in GAMECODE for f in ("doors.hc", "plats.hc", "triggers.hc")]
    src = {p: (ROOT / p).read_text(errors="replace") for p in paths}
    fails = checks(src)
    if fails:
        print("\n".join("FAIL: " + f for f in fails))
        return 1
    missed = []
    for path, a, b in MUTANTS:
        if src[path].count(a) != 1:
            missed.append("mutant source not found once in %s: %r" % (path, a[:50]))
            continue
        if not checks(dict(src, **{path: src[path].replace(a, b)})):
            missed.append("mutant not caught in %s: %r -> %r" % (path, a[:50], b[:50]))
    if missed:
        print("\n".join("FAIL: " + m for m in missed))
        return 1
    print("PASS Quake fixtures: key and train stop sounds, once-triggers, start map triggers, "
          "Quake's message text and beeps, key sounds in quake-maps and the sigil "
          "(#1228..#1231, #1239, #1247, #1255): "
          "%d mutants caught" % len(MUTANTS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
