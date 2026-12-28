/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "adapter.h"
#include <setjmp.h>
static jmp_buf *record_callback;
#define HOST_CALLBACK(call) do { \
    jmp_buf env; \
    record_callback = &env; \
    if (setjmp(env)) { record_callback = NULL; return 1; } \
    call; \
    record_callback = NULL; \
    return 0; \
} while (0)
#include "host_save.h"
#undef HOST_CALLBACK
/* Use the checked Rust symbols, then raise the trapped diagnostic on the
 * fixture's C stack, just like the live host's recovery boundary. */
static char diagnostic[256];
void Host_RecordError(const char *text) { q_strlcpy(diagnostic, text, sizeof(diagnostic)); }
static void propagate(int failed) { if (failed) Host_Error("%s", diagnostic); }
extern int Host_TryGip(const char *, const char *, int, int, int *);
static int run_gip(const char *name, const char *spot, int mode, int writing)
{
    int result;
    propagate(Host_TryGip(name, spot, mode, writing, &result));
    return result;
}
#define SaveGamestate(clients) run_gip(NULL, NULL, clients, 1)
#define LoadGamestate(name, spot, mode) run_gip(name, spot, mode, 0)
extern int Host_TrySavegame(void), Host_TryLoadgame(void), Host_TryDeleteSave(void);
#define Host_Savegame_f() propagate(Host_TrySavegame())
#define Host_Loadgame_f() propagate(Host_TryLoadgame())
#define Host_DeleteSave_f() propagate(Host_TryDeleteSave())
#ifndef SERVERONLY
int Host_ClientIntermission(void) { return cl.intermission; }
extern int Host_TrySaveGameToName(const char *, int, int *);
static int named_save(const char *name, int quiet)
{
    int result;
    propagate(Host_TrySaveGameToName(name, quiet, &result));
    return result;
}
#define Host_SaveGameToName named_save
#endif
int PR_TryExecuteProgram(func_t fn, const char *name)
{
    PR_ExecuteProgram(fn, name);
    return 0;
}
#define CHECK_TITLE
#include "scenarios.inc"
