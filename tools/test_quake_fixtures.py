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

Chthon's electrodes are Quake's in both modes (#1195 stage 3).  Quake's
event_lightning cannot run in quake-cross (its lightning_use moves the
electrodes through Quake's door fields, which the crossover image keeps
apart from the Hexen II doors'), and Hexen II has none, so the engine
plays boss.qc's lightning_use from the hook and lightning_fire's think
after each frame's physics (SV_QuakeFixturesFrame): the electrodes must
be level, the bolt lasts a second and sends them back, and Chthon,
Quake's own in quake-cross, the Quake maps mode's stand-in otherwise,
takes one bolt at skill 0 and three above, and nothing else.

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
  - the registered gate reads FS_QuakeRegistered;
  - boss.qc's rules for the electrodes, the bolt and Chthon's health,
    the frame hook after SV_Physics, and the Hexen II gamecode they lean
    on: an empty info_player_start for the use, door_go_down for the
    return, FL_GODMODE for the stand-in, SUB_UseTargets's delay for the
    timing of its death.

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
HOST = "engine/hexen2/host.c"
SPAWN = "engine/h2shared/quakemap_spawn.h"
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
    for f in ("ED_QuakeKeySound", "ED_QuakeTrySound", "ED_QuakeTalkSound", "ED_QuakeLightningUse"):
        body = func_body(ed, f)
        check("progs != pr_cross_image" not in body, "%s gives the Quake maps mode another file" % f)
        played |= set(re.findall(r'QUAKE_SOUND_PREFIX "([^"]+)"', body))
    fs = src[QUAKEFS]
    allowed = re.search(r"const FS_QUAKE_MAPS_SOUNDS: \[&\[u8\]; \d+\] = \[(.*?)\];", fs, re.S)
    mounted = set(re.findall(r'b"sound/([^"]+)"', allowed.group(1))) if allowed else set()
    check(len(played) == 8 and played == mounted,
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

    lightning_checks(src, check)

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


def lightning_checks(src, check):
    """Chthon's electrodes (#1195 stage 3)."""
    ed, host, spawn = src[EDICT], src[HOST], src[SPAWN]
    load = func_body(ed, "ED_QuakeFixturesLoading")
    for name in ("info_player_start", "monster_use", "door_go_down", "T_Damage"):
        check('ED_FindH2Function ("%s")' % name in load, "%s is not looked up among Hexen II's functions" % name)
    check(".op != OP_DONE))\n\t\tqm_lightning_use = 0;" in load,
          "the lightning's use is not checked to be an empty function")
    for name in ("boss_shocka1", "boss_shockb1", "boss_shockc1"):
        check('ED_FindQuakeFunction ("%s")' % name in load, "Quake's %s is not looked up" % name)
    check("progs != pr_cross_image)\n\t\treturn 0;" in func_body(ed, "ED_FindQuakeFunction"),
          "Quake's boss functions are looked up outside quake-cross")
    check(re.search(r'qm_fixture_calls &&\s*!strcmp \(PR_GetString\(ent->v.classname\), "event_lightning"\)\)'
                    r'\s*func = ED_QuakeLightning \(ent\);', ed),
          "event_lightning does not spawn as the engine's, in both modes")
    li = func_body(ed, "ED_QuakeLightning")
    check("ent->v.use = qm_lightning_use;" in li and "return &pr_functions[qm_lightning_use];" in li,
          "event_lightning is not given the empty use the hook answers")
    check('PR_CrossPrecacheModel ("progs/bolt3.mdl");' in li and
          'PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss1/pain.wav");' in li and
          li.index('PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "misc/power.wav");') < li.index("if (progs == pr_cross_image)"),
          "the bolt's sound, model or Chthon's pain are not precached where they play")
    call = func_body(ed, "ED_QuakeFixtureCall")
    check("if (self->v.use != fnum || !ED_IsQuakeLightning (self))" in call and
          "ED_QuakeLightningUse (self);" in call,
          "an event_lightning's use is not answered with lightning_use")
    check(re.search(r"memcpy \(parms, &pr_globals\[OFS_RETURN\], sizeof\(parms\)\);\s*"
                    r"ED_QuakeLightningUse \(self\);\s*memcpy \(&pr_globals\[OFS_RETURN\], parms", call),
          "lightning_use's calls overwrite the parameters of the call that set it off")
    check("else if (fnum == qm_monster_use)\n\t\tED_QuakeBossAwake (self);" in call,
          "the stand-in's waking does not set the bolts it takes")
    run = func_body(ed, "ED_QuakeRun")
    check("int\tostatement = pr_xstatement" in run and "pr_xstatement = ostatement;" in run and
          "pr_argc = oargc;" in run,
          "a call made inside OP_CALL leaves pr_xstatement or pr_argc as the nested call left them")

    use = func_body(ed, "ED_QuakeLightningUse")
    check("end->_float >= t + 1.0f)" in use, "a second use within the same frame fires again")
    check("(s1 != QM_STATE_TOP && s1 != QM_STATE_BOTTOM) ||\n\t    (s2 != QM_STATE_TOP && s2 != QM_STATE_BOTTOM) || s1 != s2)"
          in use, "the bolt fires with the electrodes moving or not level")
    check("le1->v.nextthink = -1;\n\tle2->v.nextthink = -1;" in use and "end->_float = t + 1.0f;" in use,
          "the electrodes are not held for the second the bolt lasts")
    check('ED_QuakeSound (self, QUAKE_SOUND_PREFIX "misc/power.wav");' in use and
          "ED_QuakeLightningHit (self, s1 == QM_STATE_TOP);" in use,
          "lightning_use does not sound power.wav, or hurts Chthon with the electrodes up")
    check(re.search(r"#define\tQM_STATE_TOP\t+0\b", ed) and re.search(r"#define\tQM_STATE_BOTTOM\t+1\b", ed),
          "the door states are not both games' (TOP 0, BOTTOM 1)")
    fire = func_body(ed, "ED_QuakeLightningFire")
    check(re.search(r"if \(t >= end->_float\)\s*\{\s*\*sv_globals.time = t;\s*if \(qm_door_go_down\)\s*\{\s*"
                    r"ED_QuakeRun \(qm_door_go_down, le1\);\s*ED_QuakeRun \(qm_door_go_down, le2\);", fire),
          "the electrodes do not go back once the bolt is done")
    check("next->_float = t + 0.1f;" in fire, "the bolt is not sent every 0.1 seconds")
    check("p1[2] = le1->v.absmin[2] - 16;" in fire and "p2[2] = le2->v.absmin[2] - 16;" in fire and
          "VectorMA (p2, -100, dir, p2);" in fire and "(le1->v.mins[i] + le1->v.maxs[i]) * 0.5" in fire,
          "the bolt does not run where Quake's does")
    check("QM_TE_LIGHTNING3" in fire.split("else")[0] and "QM_TE_STREAM_LIGHTNING" in fire.split("else")[-1],
          "the bolt is not Quake's beam in quake-cross and Hexen II's stream in quake-maps")
    hit = func_body(ed, "ED_QuakeLightningHit")
    check("boss->v.enemy = activator;\n\t\tif (!down || boss->v.health <= 0)" in hit and
          'ED_QuakeSound (boss, QUAKE_SOUND_PREFIX "boss1/pain.wav");' in hit and
          "boss->v.health -= 1;" in hit,
          "Quake's Chthon is not hurt as lightning_use hurts him")
    check("shock = boss->v.health >= 2 ? qm_boss_shock[0] :\n\t\t\tboss->v.health == 1 ? qm_boss_shock[1] :\n"
          "\t\t\tboss->v.health == 0 ? qm_boss_shock[2] : 0;" in hit,
          "Quake's Chthon does not play boss_shocka1, b1 and c1 by his health")
    check("if (!down || self->v.health <= 0)\n\t\treturn;\n\tself->v.health -= 1;" in hit,
          "the stand-in's bolts are not counted as Quake's boss health")
    check(re.search(r"delay->_float = 1\.9;\s*boss->v.flags = \(int\)boss->v.flags & ~FL_GODMODE;", hit),
          "the stand-in's death does not fire its targets when Quake's boss_death10 does")
    check("G_INT(OFS_PARM0) = EDICT_TO_PROG (boss);" in hit and "ED_QuakeRun (qm_t_damage, boss);" in hit,
          "the stand-in's last bolt does not kill it")
    check("e->v.health = skill.value == 0 ? 1 : 3;" in func_body(ed, "ED_QuakeBossAwake"),
          "the stand-in does not take Quake's boss health (1 at skill 0, 3 above) when it wakes")
    boss = func_body(ed, "ED_QuakeBoss")
    check('"monster_boss")' in boss and "FL_MONSTER" in boss, "the boss is not Quake's or the stand-in")
    check('"monster_shambler",\n\t\t"monster_boss",' in ed, "quake-cross does not spawn Quake's own Chthon")
    loaded = func_body(ed, "ED_QuakeMapLoaded")
    check("if (!ent->v.target && qm_boss_name && ED_IsQuakeLightning (ent))" in loaded,
          "event_lightning is not aimed at the stand-in")
    check("qm_boss_standin->v.flags = (int)qm_boss_standin->v.flags | FL_GODMODE;" in loaded,
          "the stand-in can be hurt by what cannot hurt Chthon")
    check('"event_lightning"' not in spawn.split("qm_world[]")[-1] and "trap_lightning" not in spawn,
          "event_lightning is still a Hexen II trap_lightning in quake-maps")
    frame = func_body(ed, "SV_QuakeFixturesFrame")
    check("if (next->_float <= sv.time)" in frame and "*sv_globals.time = next->_float;" in frame and
          "ED_QuakeLightningFire (e, next->_float);" in frame,
          "the bolt does not run at its think time")
    check(host.count("SV_Physics ();\n\t\tSV_QuakeFixturesFrame ();\n\t\tSV_EntTrace ();") == 2,
          "the bolt does not run after each frame's physics, before the trace")
    check("qm_lightning_pending = true;" in load, "a savegame's bolt is not picked up")

    for d in GAMECODE:
        client, subs, damage, const, doors = (src[d + f] for f in
                                                 ("/client.hc", "/subs.hc", "/damage.hc", "/constant.hc", "/doors.hc"))
        check(re.search(r"^void\(\)\s*info_player_start\s*=\s*\{\s*\};", client, re.M),
              "%s info_player_start is not empty: the lightning's use would run it" % d)
        check(re.search(r"\bif\s*\(\s*targ\.flags\s*&\s*FL_GODMODE\s*\)\s*return;", damage),
              "%s T_Damage no longer spares FL_GODMODE: the stand-in could be shot down" % d)
        check(re.search(r"^float\s+STATE_TOP\s*=\s*0;", const, re.M) and
              re.search(r"^float\s+STATE_BOTTOM\s*=\s*1;", const, re.M),
              "%s door states are not Quake's" % d)
        check(re.search(r"if\s*\(\s*self\.delay\s*\)", qc_body(subs, "SUB_UseTargets")),
              "%s SUB_UseTargets has no delay: the stand-in's death would open the exit at once" % d)
        down = qc_body(doors, "door_go_down")
        check("self.noise2" in down and "self.state = STATE_DOWN;" in down and "self.pos1" in down,
              "%s door_go_down no longer returns a door as Quake's does" % d)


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
    # Chthon's electrodes (#1195)
    (EDICT, '"monster_shambler",\n\t\t"monster_boss",', '"monster_shambler",'),
    (EDICT, " || s1 != s2)", ")"),
    (EDICT, "\tle1->v.nextthink = -1;\n", ""),
    (EDICT, "next->_float = t + 0.1f;", "next->_float = t + 0.2f;"),
    (EDICT, "\t\t\tED_QuakeRun (qm_door_go_down, le2);\n", ""),
    (EDICT, "p1[2] = le1->v.absmin[2] - 16;", "p1[2] = le1->v.absmin[2] + 16;"),
    (EDICT, "boss->v.health >= 2 ? qm_boss_shock[0]", "boss->v.health >= 2 ? qm_boss_shock[1]"),
    (EDICT, "e->v.health = skill.value == 0 ? 1 : 3;", "e->v.health = 3;"),
    (EDICT, "\t\tqm_boss_standin->v.flags = (int)qm_boss_standin->v.flags | FL_GODMODE;\n", "\t\t;\n"),
    (EDICT, "delay->_float = 1.9;", "delay->_float = 0;"),
    (EDICT, "\tpr_xstatement = ostatement;\n", ""),
    (EDICT, "\t\tmemcpy (&pr_globals[OFS_RETURN], parms, sizeof(parms));\n", ""),
    (EDICT, ".op != OP_DONE))\n\t\tqm_lightning_use = 0;", ".op == -1))\n\t\tqm_lightning_use = 0;"),
    (EDICT, "if (self->v.use != fnum || !ED_IsQuakeLightning (self))", "if (!ED_IsQuakeLightning (self))"),
    (EDICT, "end->_float >= t + 1.0f)", "end->_float > t)"),
    (EDICT, "\tED_QuakeSound (self, QUAKE_SOUND_PREFIX \"misc/power.wav\");\n", ""),
    (EDICT, "ED_QuakeLightningHit (self, s1 == QM_STATE_TOP);", "ED_QuakeLightningHit (self, 1);"),
    (EDICT, "\tqm_lightning_pending = true;\n\tif (qm_fired_count", "\tif (qm_fired_count"),
    (SPAWN, '\t{ "misc_explobox",', '\t{ "event_lightning",\t0, { "trap_lightning" },\t0, 0, QM_KEEP_AT },\n\t{ "misc_explobox",'),
    (HOST, "\t\tSV_QuakeFixturesFrame ();\n\t\tSV_EntTrace ();\n\t}\n\n// send", "\t\tSV_EntTrace ();\n\t}\n\n// send"),
    (QUAKEFS, '    b"sound/misc/power.wav",\n', ''),
    ("gamecode/hc/h2/client.hc", "void() info_player_start =\n{\n};", "void() info_player_start =\n{\n\tself.health = 1;\n};"),
    ("gamecode/hc/portals/damage.hc", "\tif (targ.flags & FL_GODMODE)\n\t\treturn;", "\tif (targ.flags & FL_GODMODE)\n\t\ttarg.health = targ.health;"),
]


def main():
    paths = [EDICT, EXEC, QUAKEFS, HOST, SPAWN] + \
        ["%s/%s" % (d, f) for d in GAMECODE
         for f in ("doors.hc", "plats.hc", "triggers.hc", "client.hc", "subs.hc", "damage.hc", "constant.hc")]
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
          "Quake's message text and beeps, key sounds in quake-maps, the sigil "
          "and Chthon's electrodes (#1228..#1231, #1239, #1247, #1255, #1195): "
          "%d mutants caught" % len(MUTANTS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
