#!/usr/bin/env python3
"""Data-free regression test for HexenWorld local presentation routing."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def function(path, signature):
    text = (ROOT / path).read_text()
    start = text.index(signature)
    brace = text.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def main():
    hw = (ROOT / "engine/hexen2/cl_hw.c").read_text()
    view = (ROOT / "engine/rust/src/cl_view.rs").read_text()

    # test_client_baseline.c exercises kick, tint and flag messages on the wire.
    assert "case HW_SVC_MUZZLEFLASH:\n\t\t\tHWCL_ParseMuzzleFlash ();" in hw
    # Other connection cleanup may run between clearing client state and
    # resetting local presentation (for example, clearing the HW string table).
    # Keep the invariant about both connection paths without requiring the two
    # calls to be adjacent.
    assert hw.count("CL_ClearState ();") == 2
    assert hw.count("HWCL_ResetPresentation ();") == 2
    assert "V_ResetPunchAngle ();" not in function(
        "engine/hexen2/cl_hw.c", "static void HWCL_ResetPresentation")
    clear_state = (ROOT / "engine/rust/cl_entities/tests/reset.inc").read_text()
    assert "V_DecayPunchAngle ();" in hw
    assert "HWCL_ViewModelVisible" in view

    prelude = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define PITCH 0
#define YAW 1
#define ROLL 2
#define STAT_WEAPON 2
#define MAX_MODELS 8
#define MAX_EFRAGS 4
#define LERP_RESETANIM 4
typedef struct qmodel_s { int id, numframes; } qmodel_t;
typedef float vec3_t[3];
typedef struct { qmodel_t *model; int frame, effects, scale, drawflags, abslight, lerpflags; unsigned char colorshade; } entity_t;
typedef struct efrag_s { void *other[3]; struct efrag_s *entnext; } efrag_t;
typedef unsigned char byte;
extern void CL_ClearState(void);
typedef struct { int value; } dlight_t;
typedef struct { int value; } lightstyle_t;
typedef struct { int allowoverflow, overflowed; byte *data; int maxsize, cursize; const char *name; } sizebuf_t;
sizebuf_t net_message;
extern int msg_readcount, msg_badread;
void MSG_BeginReading(void);
int MSG_ReadByte(void);
typedef struct {
    vec3_t punchangle;
    double punchtime, time;
    qmodel_t *model_precache[MAX_MODELS];
    entity_t viewent;
    efrag_t *free_efrags;
    byte current_frame, current_sequence, reference_frame, last_frame, last_sequence, need_build;
    int num_statics;
} client_state_t;
typedef struct { int weaponframe, effects, scale, drawflags, abslight; } hwcl_entity_state_t;
static struct { int stats[32]; } hwcl_server_state;
client_state_t cl;
static struct { sizebuf_t message; } cls;
static struct { int active; } sv;
static efrag_t cl_efrags[MAX_EFRAGS];
static entity_t cl_entities[8];
static entity_t cl_static_entities[8];
static dlight_t cl_dlights[8];
static lightstyle_t cl_lightstyle[8];
static int hwcl_view_drawflags;
double host_frametime;
extern vec3_t v_punchangles[2];
void V_ResetPunchAngle(void);
void V_DecayPunchAngle(void);
void V_ApplyPunchAngle(vec3_t, float);
void CL_ShutdownCSProgs(void) {}
void Host_ClearMemory(void) { memset(&cl, 0, sizeof(cl)); }
void CL_ClearTEnts(void) {}
void CL_ClearEffects(void) {}
void CL_Muzzle_Clear(void) {}
void CL_DemoKeys_Clear(void) {}	/* demo rewind keyframes, #76 */
struct { double start; float strength; double remaining; int pick; } v_bloodscreen;
void SCR_SetPlaqueMessage(const char *message) { (void)message; }
void SB_InvReset(void) {}
#define VectorCopy(a,b) memcpy((b), (a), sizeof(vec3_t))
#define VectorClear(a) memset((a), 0, sizeof(vec3_t))
'''
    test = r'''
int main(void) {
    qmodel_t old = {1, 0}, weapon = {2, 0};
    hwcl_entity_state_t state = {7, 11, 12, 13, 14};
    cl.viewent.model = &old;
    cl.model_precache[3] = &weapon;
    hwcl_server_state.stats[STAT_WEAPON] = 3;
    HWCL_ApplyViewModel(&state);
    assert(cl.viewent.model == &weapon && cl.viewent.frame == 7);
    assert(cl.viewent.effects == 11 && cl.viewent.scale == 12);
    assert(cl.viewent.drawflags == 13 && cl.viewent.abslight == 14);
    assert(cl.viewent.lerpflags & LERP_RESETANIM);
    cl.viewent.lerpflags = 1;
    HWCL_ApplyViewModel(&state);
    assert(cl.viewent.lerpflags == 1);
    R_SetViewModel(&cl.viewent, NULL);
    assert(!cl.viewent.model && cl.viewent.lerpflags == (1 | LERP_RESETANIM));

    /* Mods can transiently pair a new model with an old weapon frame. */
    weapon.numframes = 4;
    HWCL_ApplyViewModel(&state);
    assert(cl.viewent.frame == 0);
    weapon.numframes = 0;

    /* Tint, two independent view flags, then clear just one of them. */
    byte wire[] = {53, 231, 56, 64, 56, 128, 57, 64, 53};
    net_message.data = wire;
    net_message.cursize = sizeof(wire);
    MSG_BeginReading();
    read_view_command();
    read_view_command();
    HWCL_ApplyViewModel(&state);
    assert(cl.viewent.drawflags == (13 | 64));
    assert(cl.viewent.colorshade == 231);
    read_view_command();
    state.drawflags = 8; /* later player update omits the view-only flag */
    HWCL_ApplyViewModel(&state);
    assert(cl.viewent.drawflags == (8 | 64 | 128));
    read_view_command();
    HWCL_ApplyViewModel(&state);
    assert(cl.viewent.drawflags == (8 | 128));
    assert(cl.viewent.colorshade == 231 && !msg_badread && msg_readcount == 8);
    read_view_command();
    assert(msg_badread && msg_readcount == 9);

    hwcl_server_state.stats[STAT_WEAPON] = MAX_MODELS;
    HWCL_ApplyViewModel(&state);
    assert(cl.viewent.model == NULL);

    cl.punchtime = 10;
    cl.punchangle[PITCH] = -5;
    host_frametime = 0.1;
    V_DecayPunchAngle();
    assert(cl.punchangle[PITCH] == -4 && v_punchangles[0][PITCH] == -4);
    vec3_t angles = {1,2,3};
    cl.time = 0.05;
    host_frametime = 0;
    V_DecayPunchAngle();
    V_ApplyPunchAngle(angles, 0);
    assert(angles[0] == 1);
    V_ApplyPunchAngle(angles, 2);
    assert(angles[0] == -1 && cl.punchtime == 0);
    V_ApplyPunchAngle(angles, 1);
    assert(angles[0] == -5 && angles[1] == 2 && angles[2] == 3);
    host_frametime = 0.1f;
    V_DecayPunchAngle();
    assert(cl.punchangle[PITCH] == -3 && v_punchangles[1][PITCH] == -4);
    host_frametime = 1.0f;
    V_DecayPunchAngle();
    assert(cl.punchangle[PITCH] == 0 && v_punchangles[0][PITCH] == 0);

    /* Zero elapsed frame time keeps pitch unchanged. The pitch-only HW
       sample must still blend out yaw and roll from the H2 sample. */
    cl.time = 2;
    cl.punchangle[PITCH] = -2;
    cl.punchangle[YAW] = 6;
    cl.punchangle[ROLL] = -8;
    V_ResetPunchAngle();
    cl.time = 3;
    host_frametime = 0;
    V_DecayPunchAngle();
    assert(cl.punchtime == 3 && !cl.punchangle[YAW] && !cl.punchangle[ROLL]);
    assert(v_punchangles[1][YAW] == 6 && v_punchangles[1][ROLL] == -8);
    cl.time = 3.05;
    VectorClear(angles);
    V_ApplyPunchAngle(angles, 2);
    assert(angles[PITCH] == -2 && angles[YAW] == 3 && angles[ROLL] == -4);

    /* CL_ClearState is the shared level/connection boundary.  It must rebase
       global punch history after clearing cl, without relying on HW wrappers. */
    cl.time = 20;
    cl.punchangle[PITCH] = 0;
    v_punchangles[0][PITCH] = v_punchangles[1][PITCH] = -2;
    cl.num_statics = 8;
    for (int i = 0; i < cl.num_statics; i++) {
        cl_static_entities[i].model = &old;
        cl_static_entities[i].lerpflags = LERP_RESETANIM;
    }
    cls.message.cursize = 10;
    v_bloodscreen.start = 20;
    CL_ClearState();
    assert(!cls.message.cursize && v_bloodscreen.start == -1);
    assert(cl.free_efrags == cl_efrags && !cl_efrags[MAX_EFRAGS-1].entnext);
    assert(cl.punchangle[PITCH] == 0 &&
           v_punchangles[0][PITCH] == 0 &&
           v_punchangles[1][PITCH] == 0 && cl.punchtime == 0);
    /* A smaller map, then an aborted load before the next full map.
       Reused slots must not retain any previous model or animation. */
    assert(cl.num_statics == 0);
    sv.active = 1;
    cl.num_statics = 1;
    cl_static_entities[0].model = &weapon;
    CL_ClearState();
    CL_ClearState();
    for (int i = 0; i < 8; i++)
        assert(!cl_static_entities[i].model && !cl_static_entities[i].lerpflags);
    puts("PASS: HW viewmodel state and shared punch reset boundary");
    return 0;
}
'''
    source = (prelude +
              view_defs + "\nstatic void read_view_command(void) {\n"
              "    int command = MSG_ReadByte();\n    switch (command) {\n" +
              view_cases + "default: assert(0);\n    }\n}\n" +
              clear_state + "\n" +
              function("engine/hexen2/render.h", "static inline void R_SetViewModel") + "\n" +
              function("engine/hexen2/cl_hw.c",
                       "static int HWCL_ClampModelFrame") + "\n" +
              function("engine/hexen2/cl_hw.c",
                       "static void HWCL_ApplyViewModel") + "\n" +
              test)
    with tempfile.TemporaryDirectory(prefix="hw-viewmodel-feedback-") as tmp:
        cfile = Path(tmp) / "presentation.c"
        binary = Path(tmp) / "presentation"
        cfile.write_text(source)
        # Compile the shipping recoil module against the fixture's client prefix.
        punch = Path(tmp) / "punch.rs"
        punch.write_text(r'''
#![no_std]
mod cl_storage {
    #[repr(C)]
    pub struct Client { pub punch: [f32; 3], pub punch_time: f64, pub time: f64 }
    extern "C" { pub static mut cl: Client; }
}
mod host_frame { extern "C" { pub static host_frametime: f64; } }
''' + f'#[path = "{ROOT}/engine/rust/src/cl_clock.rs"] mod cl_clock;\n'
    + f'#[path = "{ROOT}/engine/rust/src/cl_punch.rs"] mod cl_punch;\n')
        obj = Path(tmp) / "punch.o"
        subprocess.run(["rustc", "--edition=2021", "--crate-type=lib", "--emit=obj",
                        "-O", "-Cpanic=abort", str(punch), "-o", str(obj)], check=True)
        subprocess.run(["cargo", "build", "--manifest-path", str(ROOT / "engine/rust/Cargo.toml"),
                        "--offline", "--release", "--features", "cl_entities,cl_parse_h2", "--target-dir", tmp], check=True)
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra",
            "-Werror", str(cfile), str(obj), str(Path(tmp) / "release/libengine_rs.a"),
            "-Wl,--gc-sections", "-lm", "-o", str(binary)
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
