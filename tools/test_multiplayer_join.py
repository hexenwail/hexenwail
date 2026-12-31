#!/usr/bin/env python3
"""Data-free regression tests for the production join and HW search-path code.

Link the production Rust frame, drain and join code against a scripted
transport. No renderer, proprietary paks, or running server needed.
Runtime gameplay coverage remains in the multiplayer smoke tests.
"""
import os
from pathlib import Path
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


PRELUDE = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <setjmp.h>
#include <stdarg.h>
#define H2W_INTEGRATED 1
#define MAX_QPATH 64
#define MAX_OSPATH 256
#define __thisfunc__ __func__
typedef int qboolean;
#define true 1
#define false 0
#define q_strcasecmp strcasecmp
#define q_strncasecmp strncasecmp
static void q_strlcpy(char *d, const char *s, size_t n) { snprintf(d,n,"%s",s); }
'''

FS_STUBS = r'''
typedef struct path_s { struct path_s *next; char name[64]; } searchpath_t;
static searchpath_t base = {NULL,"data1"}, local = {&base,"localmod"};
static searchpath_t *fs_searchpaths = &local, *fs_base_searchpaths = &base;
static char fs_gamedir_nopath[64] = "localmod";
static char fs_gamedir[256] = "/base/localmod", fs_userdir[256] = "/user/localmod";
static unsigned int gameflags = 123;
static int added, freed;
static void Cache_Flush(void) {}
static void FS_UnwindSearchpaths(searchpath_t *mark, qboolean verbose) {
    (void)verbose;
    while (fs_searchpaths != mark) {
        assert(fs_searchpaths != &local && fs_searchpaths != &base);
        searchpath_t *next = fs_searchpaths->next;
        free(fs_searchpaths); freed++; fs_searchpaths = next;
    }
}
static void FS_AddGameDirectory(const char *dir, qboolean base_fs) {
    (void)base_fs;
    searchpath_t *p = calloc(1,sizeof(*p)); assert(p);
    q_strlcpy(p->name,dir,sizeof(p->name)); p->next=fs_searchpaths; fs_searchpaths=p;
    q_strlcpy(fs_gamedir_nopath,dir,sizeof(fs_gamedir_nopath));
    snprintf(fs_gamedir,sizeof(fs_gamedir),"/base/%s",dir);
    snprintf(fs_userdir,sizeof(fs_userdir),"/user/%s",dir);
    gameflags |= 256; added++;
}
'''

FS_TESTS = r'''
int main(void) {
    const char *bad[] = {"", ".", "..", "../siege", "a/b", "a\\b", "C:siege",
        "data1", "PORTALS", "siege\nquit", "siege;quit", "a\"b", "a b", "a..b"};
    for (size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++) {
        assert(!FS_HWGamedir(bad[i])); assert(fs_searchpaths == &local);
    }
    char longdir[80]; memset(longdir,'a',79); longdir[79]=0;
    assert(!FS_HWGamedir(longdir));
    assert(FS_HWGamedir("siege"));
    assert(!strcmp(fs_searchpaths->name,"siege"));
    assert(!strcmp(fs_searchpaths->next->name,"hw"));
    assert(fs_searchpaths->next->next == &base); /* local mod excluded */
    assert(!strcmp(fs_userdir,"/user/siege"));
    searchpath_t *unchanged = fs_searchpaths;
    assert(!FS_HWGamedir("../bad")); assert(fs_searchpaths == unchanged);
    assert(FS_HWGamedir("hw")); /* map/server switch removes previous mod */
    assert(!strcmp(fs_searchpaths->name,"hw")); assert(fs_searchpaths->next == &base);
    assert(FS_HWGamedir("siege")); /* reconnect does not accumulate paths */
    assert(FS_HWGamedir("siege"));
    FS_HWRestore();
    assert(fs_searchpaths == &local && local.next == &base);
    assert(!strcmp(fs_gamedir_nopath,"localmod"));
    assert(!strcmp(fs_gamedir,"/base/localmod"));
    assert(!strcmp(fs_userdir,"/user/localmod")); assert(gameflags == 123);
    FS_HWRestore(); assert(added == freed); /* idempotent disconnect */
    puts("PASS: safe HW/mod layering, invalid gamedirs, repeated switches and exact restoration");
}
'''

DRAIN = r'''
#![allow(non_snake_case, non_upper_case_globals)]
use core::ffi::c_int;
type DemoResult<T> = Result<T, ()>;
const CONNECTED: i32 = 2;
#[repr(C)] struct Client { state: i32, demoplayback: i32, demonum: i32, signon: i32, message: i32, netcon: *mut core::ffi::c_void, spawnparms: [c_char; 16] }
#[repr(C)] struct Fields { last_received: *mut f32 }
extern "C" {
    static mut cls: Client;
    static mut realtime: f64;
    static Demo_Fields: Fields;
    fn CL_AdvanceTime();
    fn CL_GetMessage() -> i32;
    fn CL_ParseServerMessage();
    fn CL_DemoKeyframe();
}
unsafe fn advance_time() -> DemoResult<()> { CL_AdvanceTime(); Ok(()) }
unsafe fn receive(force: bool) -> DemoResult<i32> {
    if force { Err(()) } else { Ok(CL_GetMessage()) }
}
unsafe fn invoke(parse: unsafe extern "C" fn()) -> DemoResult<()> { parse(); Ok(()) }
mod cl_demo { pub(super) use super::{advance_time, drain, DemoResult, CL_MessageReceived}; }
mod cl_init {
    #[repr(C)] pub struct Cvar { pub integer: i32 }
    extern "C" { pub static cl_shownet: Cvar; pub static cl_muzzle_hw: Cvar; }
}
mod host_frame { pub(super) use super::realtime; }
mod cl_muzzle { extern "C" { pub fn acknowledge(ack: i32, enabled: bool, now: f64); } }
mod host_stats { extern "C" { pub fn sample(); } }
mod cl_entities { extern "C" { pub fn relink_frame() -> i32; } }
extern "C" { fn HWCL_Active() -> i32; }
#[path = "@FRAME@"] mod client_frame;
#[no_mangle]
unsafe extern "C" fn frame() -> i32 { client_frame::frame().is_err() as i32 }
#[no_mangle]
unsafe extern "C" fn CL_AutoProtocolFallback(force: i32) -> i32 {
    connection::fallback(force != 0).map(i32::from).unwrap_or(-1)
}
use core::ffi::c_char;
const MAX_QPATH: usize = 64;
type VmResult<T> = Result<T, ()>;
unsafe fn dedicated() -> bool { cls.state == 0 }
fn status(code: i32) -> VmResult<()> { if code == 0 { Ok(()) } else { Err(()) } }
mod vm_callback {
    pub fn host_error(_: *const core::ffi::c_char) -> Result<(), ()> { Err(()) }
}
mod net_dispatch_h2 {
    extern "C" { pub fn NET_IsLocalConnection(s: *mut core::ffi::c_void) -> i32; }
}
mod msg_io {
    extern "C" { pub fn MSG_WriteByte(msg: *mut i32, value: i32); }
}
mod zone { extern "C" { pub fn Cache_Report(); } }
mod sizebuf { extern "C" { pub fn SZ_Print(msg: *mut i32, text: *const super::c_char); } }
mod libc_ffi {
    use core::ffi::{c_char, c_int};
    extern "C" {
        pub fn va(format: *const c_char, ...) -> *mut c_char;
        pub fn Host_TryPacketPrint(text: *const c_char) -> c_int;
    }
}
#[repr(C)] struct SignonState { num_statics: i32 }
#[repr(C)] struct Info { integer: i32, string: *const c_char }
unsafe fn command(text: *const c_char) { record_command(text); }
#[no_mangle]
unsafe extern "C" fn reply() -> i32 { signon_reply().is_err() as i32 }
extern "C" {
    #[link_name = "signon_state"] static cl: SignonState;
    static cl_name: Info;
    static cl_playerclass: Info;
    static cl_color: Info;
    fn record_command(text: *const c_char);
    fn SCR_EndLoadingPlaque();
    fn CL_LoadCSProgs();
    fn Host_TryPacketDebug(text: *const c_char) -> i32;
    fn Host_TryLoadingStatus(text: *const c_char) -> i32;
    #[link_name = "snprintf"] fn q_snprintf(dst: *mut c_char, n: usize, fmt: *const c_char, ...) -> i32;
    fn CL_Disconnect();
    #[link_name = "copy_name"] fn q_strlcpy(dst: *mut c_char, src: *const c_char, n: usize);
}
unsafe fn disconnect() -> VmResult<()> { invoke(CL_Disconnect) }
#[path = "@JOIN@"] mod cl_join;
#[path = "@CONNECT@"] mod connection;
#[no_mangle]
unsafe extern "C" fn join(name: *const c_char) -> i32 { connection::establish(name).is_err() as i32 }
'''


JOIN_STUBS = r'''
enum { ca_dedicated, ca_disconnected, ca_connected };
struct { int state,demoplayback,demonum,signon,message; void *netcon; char spawnparms[16]; } cls;
static struct { float last_received_message; } cl;
struct { int num_statics; } signon_state = {17};
struct { int integer; const char *string; } cl_name={0,"mage"}, cl_playerclass={2,NULL}, cl_color={0x32,NULL};
static char transcript[512];
static int cancel_notice, notices;
extern int reply(void);
char *va(const char *fmt, ...) {
    static char line[128]; va_list args;
    va_start(args,fmt); vsnprintf(line,sizeof(line),fmt,args); va_end(args); return line;
}
void record_command(const char *text) { strcat(transcript,text); }
void SZ_Print(int *msg, const char *text) { assert(msg==&cls.message); record_command(text); }
void Cache_Report(void) { record_command("|cache"); }
void SCR_EndLoadingPlaque(void) { record_command("|end"); }
void CL_LoadCSProgs(void) { record_command("|programs"); }
int Host_TryPacketDebug(const char *text) { record_command(text); return ++notices==cancel_notice; }
int Host_TryLoadingStatus(const char *text) { record_command(text); return ++notices==cancel_notice; }
const struct { float *last_received; } Demo_Fields = { &cl.last_received_message };
extern int frame(void);
extern int HWCL_TryPacketArrival(double *, int, int);
static double last_packet;
struct { int integer; } cl_shownet, cl_muzzle_hw = {1};
qboolean net_connect_no_response, m_return_onerror;
static int net_calls, hw_calls, net_result, hw_result=1, disconnects;
static char last_net[128], last_hw[128];
double realtime;
static int reads[4], readpos, parse_signon;
extern qboolean cl_auto_h2_pending;
extern int CL_AutoProtocolFallback(int force), join(const char *name);
void copy_name(char *d, const char *s, size_t n) { q_strlcpy(d,s,n); }
static jmp_buf abort_join;
void CL_Disconnect(void) { disconnects++; cl_auto_h2_pending=false; }
int Host_TryNetConnect(const char *h, void **socket) {
    net_calls++; q_strlcpy(last_net,h,sizeof(last_net));
    *socket = net_result ? &cls : NULL;
    return 0;
}
int Host_TryHWConnect(const char *h, int *connected) {
    hw_calls++; q_strlcpy(last_hw,h,sizeof(last_hw)); *connected=hw_result; return 0;
}
static int world, stage, close_channel, cancel_shownet, shownet_lines;
void R_UpdateParticles(void) { stage = 0; }
void HWCL_Frame(void) { stage = 1; if (close_channel) world = 0; }
qboolean HWCL_Active(void) { return world; }
void HWCL_ApplyState(void) { assert(stage==2); stage=3; }
void HWCL_LinkPackedProjectiles(void) { assert(stage==4); stage=5; }
int HWCL_IncomingAcknowledged(void) { return 76; }
void acknowledge(int ack, _Bool enabled, double now) { assert(ack==76 && enabled && now==realtime && stage==1); stage=2; }
void HWCL_UpdateTempEntities(void) { assert(stage==8); stage=9; }
void CL_AdvanceTime(void) {}
int CL_GetMessage(void) { assert(readpos < 4); return reads[readpos++]; }
void CL_ParseServerMessage(void)
{
    if (parse_signon) {
        memset(&cl, 0, sizeof(cl)); /* serverinfo clears map state */
        realtime += 0.1;
        cls.signon=1;
    }
}
static int cancel_trail;
int relink_frame(void) { if (world) assert(stage==3); stage=4; return cancel_trail; }
void CL_UpdateEffects(void) { assert(stage==(world ? 5 : 4)); stage=6; }
void CL_Muzzle_ApplyEffects(void) { assert(stage==6); stage=7; }
void CL_UpdateTEnts(void) { assert(stage==7); stage=8; }
void sample(void) { assert(stage==(world ? 9 : 8)); stage=10; }
void CL_DemoKeyframe(void) {}	/* demo rewind keyframes, #76 */
static void Host_Propagate(int failed) { if (failed) longjmp(abort_join,1); }
static void CL_ReadFromServer(void) { Host_Propagate(frame()); }
static void CL_EstablishConnection(const char *host) { Host_Propagate(join(host)); }
static int cancel_connected, cancel_wait, cancel_fallback, local_socket, waits;
int Host_TryConnected(const char *name) {
    assert(!strcmp(name,last_net));
    return cancel_connected;
}
int Host_TryWaitingForServer(void) {
    waits++;
    assert(cls.state==ca_connected && !cls.message);
    return cancel_wait;
}
int Host_TryPacketPrint(const char *text) {
    if (!strcmp(text, "HexenWorld netchan established (37 payload bytes).\n")) {
        assert(last_packet==realtime && cl.last_received_message==(float)realtime);
        return ++notices==cancel_notice;
    }
    if (!strcmp(text, "\n")) {
        assert(stage==1 && !world && readpos);
        shownet_lines++;
        return cancel_shownet;
    }
    assert(!cl_auto_h2_pending && !hw_calls);
    assert(!strcmp(text, net_connect_no_response ? "No Hexen II response; trying HexenWorld...\n" :
        "Hexen II accepted but sent no signon data; trying HexenWorld...\n"));
    return cancel_fallback;
}
qboolean NET_IsLocalConnection(void *s) { (void)s; return local_socket; }
void MSG_WriteByte(int *m,int b) { *m=b; }
static void reset(void) {
    memset(&cls,0,sizeof(cls)); memset(&cl,0,sizeof(cl));
    cls.state = ca_disconnected;
    memset(reads,0,sizeof(reads)); readpos=parse_signon=0;
    net_calls=hw_calls=disconnects=0; realtime=100; cl_shownet.integer=0;
    close_channel=cancel_shownet=shownet_lines=0;
    net_result=0; hw_result=1; net_connect_no_response=0; m_return_onerror=1;
    cancel_connected=cancel_wait=cancel_fallback=local_socket=waits=0;
    cl_auto_h2_pending=false;
}
'''

JOIN_TESTS = r'''
static void check_signon(void) {
    const char *commands[] = {"", "prespawn printcmds", "name \"mage\"\nplayerclass 2\ncolor 3 2\nspawn args", "begin", ""};
    const char *remote[] = {"", "Signon 1/4: receiving entities", "Signon 2/4: spawning", "Signon 3/4: entering game", ""};
    const char *local[] = {"", "Spawning", "Spawning", "Entering game", ""};
    for (int mode=0;mode<3;mode++) for (int step=1;step<=4;step++) {
        int count = step==2 ? 3 : step==4 ? 1 : 2;
        for (int cancel=0;cancel<=count;cancel++) {
            reset(); cls.signon=step; cls.demoplayback=mode==2; local_socket=mode==1;
            strcpy(cls.spawnparms,"args"); transcript[0]=0; notices=0; cancel_notice=cancel;
            assert(reply()==(cancel!=0));
            char expected[512]; snprintf(expected,sizeof(expected),"CL_SignonReply: %d\n",step);
            if (cancel!=1 && step==2) strcat(expected,"Signon received: 17 static entities\n");
            if (!cancel || (step!=4 && cancel==count)) {
                strcat(expected,commands[step]); strcat(expected,mode ? local[step] : remote[step]);
            }
            if (!cancel && step==3) strcat(expected,"|cache");
            if (!cancel && step==4) strcat(expected,"|end|programs");
            assert(!strcmp(transcript,expected));
        }
    }
}

int main(void) {
    check_signon();
    reset(); realtime=100.0000001; notices=0; cancel_notice=2;
    assert(!HWCL_TryPacketArrival(&last_packet,1,37) && notices==1);
    realtime+=1;
    assert(!HWCL_TryPacketArrival(&last_packet,2,0) && notices==1);
    assert(last_packet==realtime && cl.last_received_message==(float)realtime);
    realtime+=1;
    assert(HWCL_TryPacketArrival(&last_packet,1,37) && notices==2);
    reset(); net_result=cancel_connected=1;
    assert(join("h2://host") && !waits && !cls.message && cls.state==ca_disconnected);
    reset(); net_result=cancel_wait=1;
    assert(join("host") && waits==1 && !cls.message && !hw_calls);
    reset(); net_result=local_socket=cancel_wait=1;
    assert(!join("local") && !waits && cls.message==1);
    reset(); net_connect_no_response=cancel_fallback=1;
    assert(join("silent") && !hw_calls && disconnects==1);
    reset(); net_result=cancel_fallback=1; CL_EstablishConnection("provisional");
    assert(CL_AutoProtocolFallback(true)==-1 && !hw_calls && disconnects==1);
    assert(!cl_auto_h2_pending && !CL_AutoProtocolFallback(true));

    reset(); net_result=1; CL_EstablishConnection("host:26900");
    assert(net_calls==1 && hw_calls==0 && cls.state==ca_connected);
    assert(cl_auto_h2_pending && cls.message==1 && cls.demonum==-1 && cls.signon==0);
    realtime += 4.9; assert(!CL_AutoProtocolFallback(false));
    realtime += .2; assert(CL_AutoProtocolFallback(false));
    assert(disconnects==2 && hw_calls==1 && !strcmp(last_hw,"host:26900"));
    reset(); net_result=1; CL_EstablishConnection("dropped");
    assert(CL_AutoProtocolFallback(true)); /* provisional qsocket died early */
    assert(hw_calls==1 && !strcmp(last_hw,"dropped"));
    reset(); net_connect_no_response=1; CL_EstablishConnection("host:26950");
    assert(net_calls==1 && hw_calls==1 && !strcmp(last_hw,"host:26950"));
    assert(!m_return_onerror);
    reset(); CL_EstablishConnection("hw://host:26950");
    assert(net_calls==0 && hw_calls==1 && !strcmp(last_hw,"host:26950"));
    reset(); net_result=1; CL_EstablishConnection("h2://host:26900");
    assert(net_calls==1 && hw_calls==0 && !strcmp(last_net,"host:26900"));
    assert(!cl_auto_h2_pending); realtime += 10; assert(!CL_AutoProtocolFallback(false));
    reset(); CL_EstablishConnection("Hw://H2://host");
    assert(!net_calls && hw_calls==1 && !strcmp(last_hw,"H2://host"));
    reset(); net_result=1; CL_EstablishConnection("H2://Host");
    assert(net_calls==1 && !hw_calls && !strcmp(last_net,"Host") && !cl_auto_h2_pending);
    reset(); net_result=1; CL_EstablishConnection("hw:/");
    assert(!strcmp(last_net,"hw:/") && cl_auto_h2_pending);
    reset(); /* an H2 rejection/error must not try another protocol */
    if (!setjmp(abort_join)) { CL_EstablishConnection("host"); assert(0); }
    assert(net_calls==1 && hw_calls==0 && m_return_onerror);
    reset(); net_connect_no_response=1;
    if (!setjmp(abort_join)) { CL_EstablishConnection("h2://host"); assert(0); }
    assert(hw_calls==0);
    reset(); net_connect_no_response=1;
    if (!setjmp(abort_join)) { CL_EstablishConnection("local"); assert(0); }
    assert(hw_calls==0);
    reset(); hw_result=0;
    if (!setjmp(abort_join)) { CL_EstablishConnection("hw://bad"); assert(0); }
    assert(net_calls==0);

    reset(); net_result=1; CL_EstablishConnection("queued"); realtime+=10;
    reads[0]=1; reads[1]=0; parse_signon=1; CL_ReadFromServer();
    assert(cls.signon==1 && !cl_auto_h2_pending && hw_calls==0 && readpos==2);
    assert(cl.last_received_message == 110); /* arrival, not load completion */
    reset(); net_result=1; CL_EstablishConnection("nop"); realtime+=10;
    reads[0]=1; reads[1]=0; CL_ReadFromServer();
    assert(hw_calls==1 && !strcmp(last_hw,"nop")); /* svc_nop cannot confirm H2 */
    reset(); net_result=1; CL_EstablishConnection("dropped");
    reads[0]=-1; CL_ReadFromServer(); assert(hw_calls==1); /* early socket loss */
    reset(); cls.demoplayback=1; cls.state=ca_connected;
    reads[0]=2; reads[1]=1; reads[2]=0; CL_ReadFromServer();
    assert(readpos==3 && cl.last_received_message==100 && !hw_calls);
    reset(); cls.netcon=&cls; cls.state=ca_connected;
    reads[0]=1; reads[1]=-1; parse_signon=1; cl_auto_h2_pending=true;
    if (!setjmp(abort_join)) { CL_ReadFromServer(); assert(0); }
    assert(!hw_calls && !cl_auto_h2_pending);
    reset(); cls.state=ca_connected; cls.netcon=&cls; cl_shownet.integer=1;
    cancel_shownet=1;
    assert(frame() && stage==1 && shownet_lines==1 && readpos==1);
    reset(); cls.state=ca_connected; cls.netcon=&cls; cl_shownet.integer=1;
    CL_ReadFromServer();
    assert(stage==10 && shownet_lines==1 && readpos==1);
    reset(); world=1; close_channel=1;
    CL_ReadFromServer();
    assert(!world && stage==1 && !readpos);
    reset(); world=1; cls.state=ca_connected; cls.netcon=&cls; cl_shownet.integer=1;
    CL_ReadFromServer();
    assert(stage==10 && !readpos && !shownet_lines);
    reset(); world=1; cancel_trail=1;
    if (!setjmp(abort_join)) { CL_ReadFromServer(); assert(0); }
    assert(stage==4); /* no projectiles, effects or stats after a failed trail */
    cancel_trail=0;
    reset(); world=1; CL_ReadFromServer();
    assert(!readpos && stage==10); world=0;
    reset(); cls.state=ca_connected; CL_ReadFromServer();
    assert(!readpos && stage==1);
    puts("PASS: automatic selection, overrides, rejection handling, and provisional H2 lifecycle");
}
'''


def main():
    fs = (ROOT / "engine/h2shared/quakefs.c").read_text()
    start = fs.index("static searchpath_t *fs_hw_saved_paths;")
    end = fs.index("\n#endif", start)
    cases = {
        "paths": PRELUDE + FS_STUBS + fs[start:end] + FS_TESTS,
        "join": PRELUDE + JOIN_STUBS + JOIN_TESTS,
    }
    with tempfile.TemporaryDirectory(prefix="multiplayer-join-") as tmp:
        obj = Path(tmp) / "drain.o"
        source = DRAIN.replace("@CONNECT@", str(ROOT / "engine/rust/src/cl_connect.rs"))
        source = source.replace("@JOIN@", str(ROOT / "engine/rust/src/cl_join.rs"))
        source = source.replace("@FRAME@", str(ROOT / "engine/rust/src/cl_receive.rs"))
        source += function("engine/rust/src/cl_demo.rs", 'unsafe extern "C" fn CL_MessageReceived(') + "\n"
        source += function("engine/rust/src/cl_demo.rs", "unsafe fn drain()")
        commands = "engine/rust/src/host_client_commands.rs"
        source += "\nmod policy { use core::ffi::CStr;\n"
        source += function(commands, "pub(super) fn spawning(") + "\n"
        source += function(commands, "pub(super) fn entering(") + "\n}\n"
        source += function(commands, "unsafe fn signon_reply()")
        subprocess.run(["rustc", "--edition=2021", "--crate-type=lib", "--emit=obj", "-O",
                        "--cfg", 'feature="cl_entities_hw"', "--cfg", 'feature="cl_hw_serverdata"', "-Cpanic=abort", "-o", obj, "-"],
                       input=source, text=True, check=True)
        for name, source in cases.items():
            cfile = Path(tmp) / (name + ".c")
            binary = Path(tmp) / name
            cfile.write_text(source)
            subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra",
                            str(cfile), *([str(obj)] if name == "join" else []), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
