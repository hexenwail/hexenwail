#!/usr/bin/env python3
"""Explicit jsHexen2 protocol 19 (#904, #941). --fixtures DIR also writes
playdemo files and raw client datagrams for standalone engine checks.

Compile the H2 and HW signon readers and the relevant production parser cases.
Link the Rust input loop, readers, playback, server writers and think timing.
No game data needed. A .dem holds server packets, never clc_move.
"""
import argparse
import os
from pathlib import Path
from struct import pack
import subprocess
import tempfile

ENGINE = Path(__file__).resolve().parents[1] / 'engine'
H2 = ENGINE / 'hexen2'
PROTOCOLS = (18, 19, 20, 21, 100)


def angles(js):
    return [pack('<f', x) if js else pack('<b', int(x * 256 / 360))
            for x in ((45.25, 90.5, -45.75) if js else (45, 90, -45))]


def demo(protocol, js_baseline=False, js_delta=False, deadline=False):
    # svc_version; svc_spawnbaseline, entity 7, model 0, origin/angle pairs.
    version = pack('<BiBf', 4, protocol, 7, 12.5)
    base = pack('<Bhh6B', 22, 7, 0, 1, 0, 2, 100, 0, 25)
    for coord, angle in zip((8, -32, 64), angles(js_baseline)):
        base += pack('<h', coord) + angle
    # U_SIGNAL | U_MOREBITS | U_ANGLE2, U_MOREBITS2, U_SCALE [| bit 20].
    update = bytes([0x91, 0x80, 4 | (16 if deadline or protocol == 100 else 0), 7])
    update += pack('<f', 45.125) if js_delta else b'\x20'
    if deadline:
        update += b'\x31'  # jsHexen2 interpolation deadline BEFORE scale
    update += bytes([120, 87])  # scale, abslight
    if protocol == 100:
        update += b'\x58'  # Hexenwail alpha AFTER scale
    update += b'\x0a' + b''.join(angles(js_delta))  # svc_setangle
    update += b'\x32' + b''.join(reversed(angles(js_delta)))  # interpolate
    update += b'\x08wire control reached\n\0'  # svc_print must remain aligned
    # Even a Raven demo has three floats in each record's *outer* header.
    return b'-1\n' + b''.join(pack('<i3f', len(msg), 1, 2, 3) + msg
                              for msg in (version, base, update))


def move(js=False, forward=320):
    # clc_frame + clc_move: timestamp, view angles, three motion shorts,
    # buttons, impulse, light. jsHexen2 adds 9 bytes, not a new command.
    return (pack('<BBBBf', 6, 2, 3, 3, 1.25) + b''.join(angles(js))
            + pack('<hhhBBB', forward, -48, 9, 3, 17, 201))


HARNESS = r'''
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "sv_main/tests/sv_main_target.h"
#include "net_defs.h"
#include "cl_muzzle.h"
#include <assert.h>
#include <strings.h>

void SV_RunClients(void);

static byte packet[MAX_MSGLEN];
sizebuf_t net_message = { .data = packet, .maxsize = MAX_MSGLEN };
client_state_t cl;
client_static_t cls;
entity_t cl_entities[MAX_EDICTS];
viddef_t vid;
byte globalcolormap[VID_GRADES*256];
cvar_t cl_shownet, r_lerpmove;
double realtime;
qboolean intro_playing;
static edict_t player;
static client_t peer;
client_t *host_client = &peer;
server_t sv;
server_static_t svs;
sv_globals_t sv_globals;
unsigned short pr_crc;
int pr_edict_size = sizeof(edict_t);
double host_frametime = .05;
unsigned int info_mask, info_mask2;
cvar_t sv_update_player, sv_update_monsters, sv_update_missiles, sv_update_misc, sv_netsort;
int sv_protocol;
cvar_t cl_rollspeed, cl_rollangle;
void SV_DropClient(qboolean crash) {
    assert(!crash && host_client == &peer);
    peer.active = false;
}
keydest_t Key_GetDest(void) { return key_game; }
void SV_ClientThink(void) { abort(); }  /* paused: parse without simulating */
static int commands;

size_t FS_fread(void *p, size_t size, size_t count, fshandle_t *fh) {
    return fread(p, size, count, stdin);
}
void CL_StopPlayback(void) { assert(feof(stdin)); }
void CL_SignonReply(void) { abort(); }
qboolean CL_Muzzle_TakeRemoved(int n) { return false; }
void CL_Muzzle_NewEntity(int n) { abort(); }
void Sys_Error(const char *fmt, ...) { abort(); }
void *Record_AllocName(int size, const char *name) { abort(); }
void Host_Error(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt); vfprintf(stderr, fmt, args); va_end(args);
    exit(19);
}
void CON_Printf(unsigned int flags, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt); vprintf(fmt, args); va_end(args);
}
void SV_ClientPrintf(unsigned int unused, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt); vfprintf(stderr, fmt, args); va_end(args);
}
qboolean NET_IsLocalConnection(struct qsocket_s *sock) {
    return sock && IS_LOOP_DRIVER(sock->driver);
}
int NET_GetMessage(struct qsocket_s *sock) {
    net_message.cursize = fread(packet, 1, sizeof(packet), stdin);
    return net_message.cursize ? 2 : 0;
}
int q_strncasecmp(const char *a, const char *b, size_t n) { return strncasecmp(a, b, n); }
void Cmd_ExecuteString(const char *s, cmd_source_t src) {
    assert(!strcmp(s, "ping"));
    commands++;
}
void CL_LatchFixAngle(void) {}
static int samples, impulses, disconnects, lost;
extern int CL_SendCmd(void);
static int hw, hw_sent;
qboolean HWCL_Active(void) { return hw; }
int CL_GetButtonBits(int *edges) {
    assert(!!edges == hw);
    if (edges) *edges = 2;
    samples++;
    return 3;
}
int Host_TryHWMove(const usercmd_t *cmd, int buttons, int edges, int impulse) {
    assert(hw && buttons == 3 && edges == 2 && impulse == 17 && cmd->forwardmove == 320);
    hw_sent++;
    return lost;
}
int CL_GetImpulse(void) { impulses++; return 17; }
void CL_Disconnect(void) { assert(lost); disconnects++; }
static usercmd_t sample;
void CL_BuildMove(usercmd_t *cmd) { *cmd = sample; }
static int writable, reliable;
qboolean NET_CanSendMessage(struct qsocket_s *sock) { return writable; }
int NET_SendMessage(struct qsocket_s *sock, sizebuf_t *data) {
    assert(writable && data == &cls.message && data->cursize == 1 && data->data[0] == 37);
    reliable++;
    return lost ? -1 : 1;
}
int NET_SendUnreliableMessage(struct qsocket_s *sock, sizebuf_t *data) {
    if (lost) return -1;
    assert(fwrite(data->data, 1, data->cursize, stdout) == (size_t)data->cursize);
    return 1;
}
const char *PR_GetString(int n) { return ""; }
static eval_t alpha;
eval_t *GetEdictFieldValue(edict_t *e, const char *field) {
    assert(!strcmp(field, "alpha"));
    return &alpha;
}
edict_t *EDICT_NUM(int n) { return &sv.edicts[n]; }
byte *Mod_LeafPVS(mleaf_t *leaf, qmodel_t *model) { abort(); }
void SV_SetIdealPitch(void) {}
int INV_UpdateExItem(ex_inventory_page_t *page, int id, int count, qboolean inc) { abort(); }
static float next_interval;
static int advance_pose;
void PR_ExecuteProgram(func_t fn, const char *name) {
    edict_t *e = PROG_TO_EDICT(*sv_globals.self);
    e->v.nextthink = *sv_globals.time + next_interval;
    e->v.frame += advance_pose;
}
void SV_PrepareClientEntities(client_t *, edict_t *, sizebuf_t *);

@PARSERS@

static void server_packets(int js) {
    static edict_t edicts[2];
    static qmodel_t world;
    static mnode_t leaf;
    static client_state2_t states;
    static ex_inventory_page_t inventory;
    static int self, other;
    static float time;
    edict_t *e = &edicts[1];
    entity_t *got = &cl_entities[1];
    sv_globals.self = &self;
    sv_globals.other = &other;
    sv_globals.time = &time;
    svs.clients = &peer;
    peer.ex_inventory = &inventory;
    svs.maxclients = 1;
    sv.edicts = edicts;
    sv.edicts[0].free = true;
    sv.num_edicts = 2;
    sv.states = &states;
    sv.worldmodel = &world;
    world.nodes = &leaf;
    leaf.contents = CONTENTS_SOLID;
    sv_update_misc.integer = sv_netsort.integer = 1;
    e->v.colormap = 1; /* player baselines carry the entity number */
    e->v.angles[0] = js ? 45.25 : 45;
    e->v.angles[1] = js ? 90.5 : 90;
    e->v.angles[2] = js ? -45.75 : -45;
    e->v.origin[2] = -24;
    assert(SV_WireLightStyles() == (js ? 64 : 256));

    /* 25 bytes left: too little for the float baseline, fine for Raven. */
    SZ_Init(&sv.signon, sv.signon_bufs[0], MAX_SIGNON_SIZE);
    sv.signon.cursize = MAX_SIGNON_SIZE - 25;
    const char *error = SvMain_TryCreateBaseline();
    if (error) Host_Error("%s", error);
    assert(sv.num_signon_buffers == js);
    int base_len = js ? 29 : 20;
    memcpy(packet, sv.signon.data + sv.signon.cursize - base_len, base_len);
    net_message.cursize = base_len;
    CL_ParseServerMessage();
    assert(got->baseline.origin[2] == -24);
    assert(VectorCompare(got->baseline.angles, e->v.angles));

    SZ_Init(&peer.message, peer.msgbuf, sizeof(peer.msgbuf));
    SZ_Clear(&net_message);
    e->v.fixangle = 1;
    SV_WriteClientdataToMessage(&peer, e, &net_message);
    assert(e->v.fixangle == 0);
    MSG_BeginReading();
    assert(MSG_ReadByte() == svc_setangle);
    for (int i = 0; i < 3; i++) assert(H2_ReadAngle(cl_protocol) == e->v.angles[i]);
    assert(MSG_ReadByte() == svc_clientdata);

    /* Eligibility uses the full think interval, the wire byte only
     * the remaining time at packet construction. */
    sv.time = 20;
    e->v.nextthink = sv.time;
    next_interval = .25;
    assert(SV_RunThink(e) && !e->sendinterval); /* no pose change or step */
    e->v.nextthink = sv.time;
    e->v.movetype = MOVETYPE_STEP;
    assert(SV_RunThink(e) && e->sendinterval == js);
    e->v.nextthink = sv.time;
    next_interval = .1;
    assert(SV_RunThink(e) && !e->sendinterval);
    e->v.movetype = MOVETYPE_NONE;
    advance_pose = 1;
    e->v.nextthink = sv.time;
    next_interval = .25;
    assert(SV_RunThink(e) && e->sendinterval == js);
    sv.time = cl.mtime[0] = 20.0625;
    for (int i = 0; i < 3; i++) e->v.angles[i] += 45;
    e->v.scale = 1.25;
    e->v.abslight = .5;
    alpha._float = .5;
    /* reference(3), flags(3), entity(1), frame(1), angles, bit 20,
     * scale(2), clear-edicts(2). Never admit a partial update. */
    int size = 12 + (js ? 12 : 3) + (js || sv_protocol == 100);
    for (int limit = size - 1; limit <= size; limit++) {
        SZ_Init(&net_message, packet, limit);
        SV_PrepareClientEntities(&peer, e, &net_message);
        assert(net_message.cursize == (limit == size ? size : 5));
    }
    assert(packet[0] == svc_reference && packet[size-2] == svc_clear_edicts && !packet[size-1]);
    CL_ParseServerMessage();
    assert(msg_readcount == size);
    assert(VectorCompare(got->angles, e->v.angles));
    assert(got->scale == 125 && got->abslight == 127 && got->frame == 1);
    assert(got->alpha == (sv_protocol == 100 ? 128 : 0));
    assert(!!(got->lerpflags & LERP_FINISH) == js);
    if (js) {
        assert(fabs(got->lerpfinish - (sv.time + 48.0 / 255)) < 1e-7);
        assert(fabs(R_DeadlineBlend(sv.time + 24.0 / 255, sv.time, got->lerpfinish) - .5) < 1e-6);
        SZ_Init(&net_message, packet, sizeof(packet));
        MSG_WriteByte(&net_message, U_SIGNAL | U_MOREBITS);
        MSG_WriteByte(&net_message, U_MOREBITS2 >> 8);
        MSG_WriteByte(&net_message, U_LERPFINISH >> 16);
        MSG_WriteByte(&net_message, 1);
        MSG_WriteByte(&net_message, 0);
        CL_ParseServerMessage();
        assert(got->lerpfinish == sv.time && R_DeadlineBlend(sv.time, sv.time, got->lerpfinish) == 1);
        SZ_Clear(&net_message);
        MSG_WriteByte(&net_message, U_SIGNAL);
        MSG_WriteByte(&net_message, 1);
        CL_ParseServerMessage();
        assert(!(got->lerpflags & LERP_FINISH));
    }
    puts("server packets aligned");
}

int main(int argc, char **argv) {
    int protocol = atoi(argv[2]);
    svs.js_protocol19 = atoi(argv[3]);
    int js = svs.js_protocol19 && protocol == 19;
    sv_protocol = protocol;
    if (!strcmp(argv[1], "server")) {
        cl_protocol = protocol;
        server_packets(js);
    } else if (!strcmp(argv[1], "send")) {
        cl_protocol = protocol;
        cl.mtime[0] = 1.25;
        cl.reference_frame = 2;
        cl.current_sequence = 3;
        cl.viewangles[0] = js ? 45.25 : 45;
        cl.viewangles[1] = js ? 90.5 : 90;
        cl.viewangles[2] = js ? -45.75 : -45;
        cls.state = ca_connected;
        cls.signon = SIGNONS;
        sample = (usercmd_t){ .forwardmove = 320, .sidemove = -48, .upmove = 9, .lightlevel = 201 };
        cls.demoplayback = true;
        CL_SendCmd();
        assert(cl.movemessages == 0 && cl.cmd.sidemove == -48);
        cls.demoplayback = false;
        CL_SendCmd();
        CL_SendCmd();
        CL_SendCmd();
        assert(samples == 4 && impulses == 4 && cl.movemessages == 3);
    } else if (!strcmp(argv[1], "lost")) {
        cls.state = ca_connected;
        cls.signon = SIGNONS;
        cl.movemessages = 2;
        lost = 1;
        CL_SendCmd();
        assert(disconnects == 1);
    } else if (!strcmp(argv[1], "hw-tick")) {
        hw = 1;
        cls.state = ca_connected;
        cls.signon = SIGNONS - 1;
        sample.forwardmove = 320;
        assert(!CL_SendCmd() && !samples && !impulses && !hw_sent);
        cls.signon = SIGNONS;
        assert(!CL_SendCmd() && samples == 1 && impulses == 1 && hw_sent == 1);
        lost = 1;
        assert(CL_SendCmd() && samples == 2 && impulses == 2 && hw_sent == 2);
        assert(!cl.movemessages && !disconnects);
    } else if (!strncmp(argv[1], "reliable", 8)) {
        byte message[16];
        SZ_Init(&cls.message, message, sizeof(message));
        MSG_WriteByte(&cls.message, 37);
        cls.state = ca_connected;
        CL_SendCmd();
        assert(!samples && !reliable && cls.message.cursize == 1);
        writable = 1;
        lost = !strcmp(argv[1], "reliable-lost");
        CL_SendCmd();
        assert(!lost && reliable == 1 && !cls.message.cursize);
        CL_SendCmd();
        MSG_WriteByte(&cls.message, 37);
        cls.demoplayback = true;
        CL_SendCmd();
        assert(!samples && reliable == 1 && !cls.message.cursize);
    } else if (!strcmp(argv[1], "move")) {
        svs.clients = &peer;
        svs.maxclients = 1;
        sv.paused = true;
        peer.active = peer.spawned = true;
        peer.edict = &player;
        SV_RunClients();
        if (!peer.active) {
            assert(!peer.num_pings && !commands && !player.v.impulse && !peer.cmd.forwardmove);
            return 19;
        }
        assert(peer.num_pings == 1 && peer.ping_times[0] == -1.25);
        assert(player.v.v_angle[0] == (js ? 45.25 : 45));
        assert(player.v.v_angle[1] == (js ? 90.5 : 90));
        assert(player.v.v_angle[2] == (js ? -45.75 : -45));
        assert(peer.cmd.forwardmove == 320 && peer.cmd.sidemove == -48 && peer.cmd.upmove == 9);
        assert(player.v.button0 && player.v.button2 && player.v.impulse == 17 && player.v.light_level == 201);
        printf("commands=%d frame=%d sequence=%d\n", commands, peer.last_frame, peer.last_sequence);
    } else {
        entity_t *e = &cl_entities[7];
        cls.demoplayback = !strcmp(argv[1], "demo");
        assert(getchar() == '-' && getchar() == '1' && getchar() == '\n');
        while (CL_ReadDemoMessage()) {
            CL_ParseServerMessage();
            assert(msg_readcount == net_message.cursize);
        }
        assert(cl_protocol == protocol && cl.mviewangles[0][2] == 3);
        assert(e->baseline.origin[1] == -4 && e->baseline.angles[1] == (js ? 90.5 : 90));
        assert(e->angles[0] == (js ? 45.25 : 45) && e->angles[1] == (js ? 45.125 : 45));
        assert(e->angles[2] == (js ? -45.75 : -45));
        assert(cl.viewangles[0] == (js ? 33.875 : 33.75));
        assert(cl.viewangles[1] == (js ? 90.5 : 90));
        assert(!!(e->lerpflags & LERP_FINISH) == (js && atoi(argv[4])));
        if (e->lerpflags & LERP_FINISH)
            assert(fabs(e->lerpfinish - (12.5 + 49.0 / 255)) < 1e-7);
        assert(e->scale == 120 && e->abslight == 87 && e->alpha == (protocol == 100 ? 88 : 0));
    }
    return 0;
}
'''


def cut(text, start, end):
    pos = text.index(start)
    return text[pos:text.index(end, pos)]


def build(tmp):
    dem = (ENGINE / 'rust/cl_demo/tests/cl_demo.c').read_text()
    parsers = '\n'.join([
        cut(dem, 'static int CL_ReadDemoMessage (void)\n{', 'static int CL_GetDemoMessage'),
        '#include "platform_input/tests/cl_input_fields.inc"',
    ])
    c = tmp / 'wire.c'
    c.write_text(HARNESS.replace('@PARSERS@', parsers))
    rust = ENGINE / 'rust'
    features = ('cl_entities_hw', 'cl_predict_hw', 'cl_hw_serverdata', 'playback_client', 'strlcpy', 'strlcat',
                'sv_phys', 'sv_main_datagram', 'sv_main_connect', 'cl_input')
    subprocess.run(['cargo', 'build', '--release', '--offline', '--quiet',
                    '--manifest-path', rust / 'Cargo.toml', '--target-dir', tmp,
                    '--features', ','.join(features)], check=True)
    obj = tmp / 'release/libengine_rs.a'
    exe = tmp / 'wire'
    cc = [os.environ.get('CC', 'cc'), '-std=gnu99', '-DWEBSOFT', '-Wno-unused',
          '-I', H2, '-I', ENGINE / 'h2shared', '-I', ENGINE.parent / 'common',
          '-I', rust, '-ffunction-sections', '-fdata-sections']
    baseline = tmp / 'baseline'
    host = rust / 'cl_parse_h2/tests/callbacks.c'
    subprocess.run([*cc, '-DH2W_INTEGRATED', Path(__file__).with_name('test_client_baseline.c'),
                    '-DTEST_BASELINE', host, rust / 'snd_playback_target.c', obj,
                    '-Wl,--gc-sections', '-lm', '-o', baseline], check=True)
    subprocess.run([baseline], check=True)
    subprocess.run([*cc, '-DTEST_WIRE', c, host,
                    rust / 'world_target.c', rust / 'phys_target.c', rust / 'sv_main/tests/sv_main_target.c',
                    obj, '-Wl,--gc-sections', '-lm', '-o', exe], check=True)
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixtures', type=Path)
    out = parser.parse_args().fixtures
    if out:
        out.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(Path(tmp))

        def check(name, mode, data, expected, protocol=19, reject=False, js=False, deadline=False):
            if out and mode != 'live':
                (out / (name + ('.dem' if mode == 'demo' else '.bin'))).write_bytes(data)
            result = subprocess.run([exe, mode, str(protocol), str(int(js)), str(int(deadline))],
                                    input=data, capture_output=True)
            assert result.returncode == (19 if reject else 0), (name, mode, result)
            if reject:
                assert b'jsHexen2' in result.stderr and b'protocol 19' in result.stderr, result
                assert b'wire control reached' not in result.stdout, result
                if mode == 'move':
                    assert b'jsHexen2' in result.stdout, result
            assert expected in (result.stderr if reject else result.stdout), result

        for mode in ('demo', 'live'):
            for p in PROTOCOLS:
                check(f'control{p}', mode, demo(p), b'wire control reached', p)
                if p != 19:
                    check(f'control{p}', mode, demo(p), b'wire control reached', p, js=True)
            check('js19', mode, demo(19, True, True, True), b'wire control reached', js=True, deadline=True)
            check('js19plain', mode, demo(19, True, True), b'wire control reached', js=True)
            check('raven_as_js', mode, demo(19), b'float angles', js=True, reject=True)
            check('js19', mode, demo(19, True, True, True), b'Illegible', reject=True)
            # Get past the baseline to exercise the entity guard independently.
            check('deadline19', mode, demo(19, False, True, True), b'bit 20', reject=True)
            check('angle19', mode, demo(19, False, True), b'Illegible', reject=True)
        for p in PROTOCOLS:
            check(f'control{p}', 'move', move(), b'commands=0 frame=2 sequence=3', p)
            for opt in (0, 1):
                subprocess.run([exe, 'server', str(p), str(opt)], check=True, stdout=subprocess.PIPE)
                sent = subprocess.check_output([exe, 'send', str(p), str(opt)])
                assert sent == move(bool(opt and p == 19)), (p, opt, sent)
        assert subprocess.check_output([exe, 'lost', '19', '0']) == b'CL_SendMove: lost server connection\n'
        subprocess.run([exe, 'hw-tick', '19', '0'], check=True)
        subprocess.run([exe, 'reliable', '19', '0'], check=True, capture_output=True)
        failure = subprocess.run([exe, 'reliable-lost', '19', '0'], capture_output=True)
        assert failure.returncode == 19 and failure.stderr == b'CL_SendCmd: lost server connection', failure
        check('js19', 'move', move(True), b'commands=0 frame=2 sequence=3', js=True)
        check('js19chain', 'move', move(True) + b'\x04ping\0\x06\x07\x08',
              b'commands=1 frame=7 sequence=8', js=True)
        check('raven_as_js', 'move', move(), b'Expected float angles', js=True, reject=True)
        check('short_float', 'move', move(True)[:-1], b'Invalid', js=True, reject=True)
        check('js19', 'move', move(True), b'incompatible', reject=True)
        # Low byte of forwardmove looks like clc_nop; then a bad command.
        check('js19nop', 'move', move(True, 257), b'incompatible', reject=True)
        # Same size as the float move, but a legal sequence after a byte move.
        check('chained19', 'move', move() + b'\x04ping\0\x06\x07\x08',
              b'commands=1 frame=7 sequence=8')
        check('client_only_prints', 'move',
              move() + b'\x04centerprint test\0\x04LoGpRiNt test\0\x04ping\0',
              b'commands=1 frame=2 sequence=3')
        check('truncated19', 'move', move() + b'\x04ping\0\x06\x07', b'Invalid', reject=True)
    print('PASS Raven/jsHexen2 protocol 19 demos, moves, signon, deltas and deadlines; 18/20/21/100 controls')


if __name__ == '__main__':
    main()
