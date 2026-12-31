/*
 * net.h -- quake's interface to the networking layer
 * Copyright (C) 1996-1997  Id Software, Inc.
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

#ifndef __H2W_NET_H
#define __H2W_NET_H

/* HexenWorld's QuakeWorld-derived transport now also links into the main
 * Hexenwail client.  Keep every external symbol in its own namespace there
 * so it can coexist with Hexen II's qsocket networking in one executable.
 * hwsv retains the historical symbols because h2shared's message reader
 * refers to net_message directly. */
#ifdef H2W_INTEGRATED
#define net_local_adr			hw_net_local_adr
#define net_loopback_adr		hw_net_loopback_adr
#define net_from			hw_net_from
#define net_message			hw_net_message
#define net_drop			hw_net_drop
#define NET_Init			HWNET_Init
#define NET_Shutdown			HWNET_Shutdown
#define NET_GetPacket			HWNET_GetPacket
#define NET_SendPacket			HWNET_SendPacket
#define NET_CheckReadTimeout		HWNET_CheckReadTimeout
#define NET_CompareAdr			HWNET_CompareAdr
#define NET_CompareBaseAdr		HWNET_CompareBaseAdr
#define NET_AdrToString			HWNET_AdrToString
#define NET_BaseAdrToString		HWNET_BaseAdrToString
#define NET_StringToAdr			HWNET_StringToAdr
#define Netchan_Init			HWNetchan_Init
#define Netchan_Transmit		HWNetchan_Transmit
#define Netchan_OutOfBand		HWNetchan_OutOfBand
#define Netchan_Process			HWNetchan_Process
#define Netchan_Setup			HWNetchan_Setup
#define Netchan_CanPacket		HWNetchan_CanPacket
#define Netchan_CanReliable		HWNetchan_CanReliable
#endif

#define	PORT_ANY		-1
#define	HWNET_MAX_MSGLEN	7500

typedef struct
{
	byte	ip[4];
	unsigned short	port;
	unsigned short	pad;
} netadr_t;

extern	netadr_t	net_local_adr;
extern	netadr_t	net_loopback_adr;
extern	netadr_t	net_from;	// address of who sent the packet
extern	sizebuf_t	net_message;

extern	cvar_t	hostname;

void		NET_Init (int port);
void		NET_Shutdown (void);
int		NET_GetPacket (void);
void		NET_SendPacket (int length, void *data, const netadr_t *to);
int		NET_CheckReadTimeout (long sec, long usec);

qboolean	NET_CompareAdr (const netadr_t *a, const netadr_t *b);
qboolean	NET_CompareBaseAdr (const netadr_t *a, const netadr_t *b);	// without port
const char	*NET_AdrToString (const netadr_t *a);
const char	*NET_BaseAdrToString (const netadr_t *a);
qboolean	NET_StringToAdr (const char *s, netadr_t *a);

//============================================================================

#define	OLD_AVG		0.99	// total = oldtotal*OLD_AVG + new*(1-OLD_AVG)

#define	MAX_LATENT	32

typedef struct
{
	qboolean	fatal_error;

	float	last_received;		// for timeouts

	// the statistics are cleared at each client begin, because
	// the server connecting process gives a bogus picture of the data

	float	frame_latency;		// rolling average
	float	frame_rate;

	int	drop_count;		// dropped packets, cleared each level
	int	good_count;		// cleared each level

	netadr_t	remote_address;

	// bandwidth estimator
	double	cleartime;		// if realtime > nc->cleartime, free to go
	double	rate;			// seconds / byte

	// sequencing variables
	int	incoming_sequence;
	int	incoming_acknowledged;
	int	incoming_reliable_acknowledged;	// single bit

	int	incoming_reliable_sequence;	// single bit, maintained local

	int	outgoing_sequence;
	int	reliable_sequence;		// single bit
	int	last_reliable_sequence;		// sequence number of last send

	// reliable staging and holding areas
	sizebuf_t	message;		// writing buffer to send to server
	byte		message_buf[HWNET_MAX_MSGLEN];

	int	reliable_length;
	byte	reliable_buf[HWNET_MAX_MSGLEN];	// unacked reliable message

	// time and size data to calculate bandwidth
	int	outgoing_size[MAX_LATENT];
	double	outgoing_time[MAX_LATENT];
} netchan_t;

extern	int	net_drop;		// packets dropped before this one

void Netchan_Init (void);
qboolean Netchan_Transmit (netchan_t *chan, int length, byte *data);
#ifdef H2W_INTEGRATED
/* Set up the accepted peer and immediately transmit the first signon request. */
void HWCL_RequestSignon (netchan_t *chan, const netadr_t *peer);
/* Checked host status. Clear any failed queue before reporting overflow. */
int HWCL_TryChannelFrame (netchan_t *chan, qboolean signed_on);
enum { HW_PACKET_REJECTED, HW_PACKET_UNRELIABLE, HW_PACKET_RELIABLE, HW_PACKET_CONNECTIONLESS };
/* NULL channel while connecting: only replies from server are eligible. */
int HWCL_ProcessPacket (netchan_t *chan, const netadr_t *server);
int HWCL_TryPacketArrival (double *last, int good_count, int bytes);
void HWCL_SendDrop (netchan_t *chan);
#endif
void Netchan_OutOfBand (const netadr_t *adr, int length, byte *data);
qboolean Netchan_Process (netchan_t *chan);
void Netchan_Setup (netchan_t *chan, const netadr_t *adr);

qboolean Netchan_CanPacket (const netchan_t *chan);
qboolean Netchan_CanReliable (const netchan_t *chan);

#endif	/* __H2W_NET_H */

