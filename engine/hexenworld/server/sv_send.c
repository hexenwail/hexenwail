/*
 * sv_send.c -- server communication module
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"

unsigned int	clients_multicast;

/* Print policy, redirect storage and wire framing: sv_redirect_hw.rs.
 * These synchronous actions keep the engine's callbacks (including recursive
 * console prints from the transport and sizebuf) outside Rust. */
extern int devlog;
typedef enum {
	PRINT_CONSOLE, PRINT_CLIENT, PRINT_BROADCAST, PRINT_COMMAND, PRINT_END
} print_source_t;

typedef enum {
	ACT_START, ACT_FORMAT, ACT_ECHO, ACT_BROADCAST_ECHO, ACT_LOG, ACT_LOOKUP,
	ACT_OPCODE, ACT_LEVEL, ACT_TEXT, ACT_PACKET, ACT_DONE
} print_action_t;

typedef struct {
	print_source_t source;
	print_action_t action;
	unsigned int flags;
	int level, developer, full_log, state, threshold, count, index, value;
	const char *text;
} print_call_t;

extern print_action_t SvRedirectHw_Next (print_call_t *call, const char *msg);
extern int SvRedirectHw_Packet (byte *data);
extern void HWNET_SendPacket (int length, void *data, const netadr_t *to);

static void SV_SendRedirect (void)
{
	byte data[8000 + 5];
	int len = SvRedirectHw_Packet (data);
	HWNET_SendPacket (len, data, &net_from);
}

static void SV_RunPrint (print_call_t *call, sizebuf_t *target, char *msg,
			 size_t len, const char *fmt, va_list *args)
{
	for (;;)
	{
		switch (SvRedirectHw_Next (call, msg))
		{
		case ACT_FORMAT:
			q_vsnprintf (msg, len, fmt, *args);
			call->text = msg;
			break;
		case ACT_ECHO:
			Sys_PrintTerm (msg);
			break;
		case ACT_BROADCAST_ECHO:
			Sys_Printf ("%s", msg);
			break;
		case ACT_LOG:
			if (sv_logfile)
			{
				fprintf (sv_logfile, "%s", msg);
				fflush (sv_logfile);
			}
			break;
		case ACT_LOOKUP:
		{
			client_t *cl = &svs.clients[call->index];
			call->state = cl->state;
			call->threshold = cl->messagelevel;
			target = &cl->netchan.message;
			break;
		}
		case ACT_OPCODE:
		case ACT_LEVEL:
			MSG_WriteByte (target ? target : &host_client->netchan.message, call->value);
			break;
		case ACT_TEXT:
			MSG_WriteString (target ? target : &host_client->netchan.message, call->text);
			break;
		case ACT_PACKET:
			SV_SendRedirect ();
			break;
		case ACT_START:
		case ACT_DONE:
			return;
		}
	}
}

void SV_EndRedirect (void)
{
	print_call_t call = { .source = PRINT_END };
	SV_RunPrint (&call, NULL, NULL, 0, NULL, NULL);
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list args;
	char msg[MAX_PRINTMSG];
	print_call_t call = { .source = PRINT_CONSOLE, .flags = flags,
		.developer = developer.integer, .full_log = devlog && sv_logfile };

	va_start (args, fmt);
	SV_RunPrint (&call, NULL, msg, sizeof(msg), fmt, &args);
	va_end (args);
}

void SV_ClientPrintf (client_t *cl, int level, const char *fmt, ...)
{
	va_list args;
	char msg[1024];
	print_call_t call = { .source = PRINT_CLIENT, .level = level,
		.threshold = cl->messagelevel };

	va_start (args, fmt);
	SV_RunPrint (&call, &cl->netchan.message, msg, sizeof(msg), fmt, &args);
	va_end (args);
}

void SV_BroadcastPrintf (int level, const char *fmt, ...)
{
	va_list args;
	char msg[1024];
	print_call_t call = { .source = PRINT_BROADCAST, .level = level,
		.count = MAX_CLIENTS, .index = -1 };

	va_start (args, fmt);
	SV_RunPrint (&call, NULL, msg, sizeof(msg), fmt, &args);
	va_end (args);
}

void SV_BroadcastCommand (const char *fmt, ...)
{
	va_list args;
	char msg[1024];
	print_call_t call = { .source = PRINT_COMMAND, .state = sv.state };

	va_start (args, fmt);
	SV_RunPrint (&call, &sv.reliable_datagram, msg, sizeof(msg), fmt, &args);
	va_end (args);
}

/* Multicast, sounds, particles and rain: engine/rust/src/sv_multicast_hw.rs. */

/* Frame updates and the send loop, SV_FindModelNumbers to SV_SendMessagesToAll:
 * engine/rust/src/sv_send_hw.rs; the model numbers live in sv_send_hw_target.c. */
