/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifdef ORACLE
#define Host_RemoveGIPFiles c_Host_RemoveGIPFiles
#define Host_DeleteSave c_Host_DeleteSave
#define Host_WriteInfoDat c_Host_WriteInfoDat
#define Host_SaveGameToName c_Host_SaveGameToName
#define Host_SubmitSave c_Host_SubmitSave
#define SaveGamestate c_SaveGamestate
#endif
#include "quakedef.h"
#include "adapter.h"

static double old_svtime = 12.125;
static int LoadGamestate(const char *, const char *, int);
static void RestoreClients(int);
#ifndef SERVERONLY
static void Host_Reconnect_f(void) { puts("reconnect"); }
#endif

#ifdef ORACLE
#include "original.h"
#include "commands.h"
const save_api_t reference = {
#else
#include "host_save.h"
#ifndef SERVERONLY
#include "web_submit.inc"
#endif
const save_api_t port = {
#endif
	Host_Savegame_f, Host_Loadgame_f, Host_DeleteSave_f,
	SaveGamestate, LoadGamestate, RestoreClients, Host_DeleteSave,
#ifndef SERVERONLY
	Host_SaveGameToName,
#endif
};
