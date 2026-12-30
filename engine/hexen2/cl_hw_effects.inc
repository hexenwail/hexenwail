/*
 * cl_hw_effects.inc -- HexenWorld client effect messages for the
 * integrated client: svc_start_effect (54), svc_turn_effect (62),
 * svc_update_effect (63) and svc_multieffect (64).
 *
 * Textually included by cl_hw.c.  GitHub #213.
 *
 * Split out of cl_hw.c so scripts/hw_ce_test.c can drive these readers
 * directly, the same way cl_hw_tent.inc is driven by hw_tent_test.c.
 *
 * The one hard duty here is byte accounting.  A reader that stops early
 * leaves the rest of the datagram unread -- and because HexenWorld puts
 * the multicast datagram after entities, and sends effects reliably, the
 * casualty is whatever followed: sounds, particles, svc_update_inv.  That
 * is the same failure svc_temp_entity had.
 *
 * Unlike the TE_* temp entities, effects are not written by gamecode.
 * The writers are engine code, and they are the contract:
 *
 *     svc_start_effect   SV_SendEffect        rust/src/sv_effect_hw.rs
 *     svc_turn_effect    PF_turneffect        h2shared/pr_cmds.c
 *     svc_update_effect  PF_updateeffect      h2shared/pr_cmds.c
 *     svc_multieffect    SV_ParseMultiEffect  rust/src/sv_effect_hw.rs
 *
 * scripts/hw_ce_layout_check.py re-derives every size from those four
 * functions and diffs them against what this file reads.
 */

/* HW wire IDs for the remaining variable and update messages. */
#define CE_HWSHEEPINATOR 44
#define CE_SCARABCHAIN 49
#define CE_HWXBOWSHOOT 52
#define CE_HWRAVENPOWER 53
#define CE_HWDRILLA 54

static qboolean HWCL_ParseEffectPayload (int wire, int packet_size)
{
	if (wire == CE_HWSHEEPINATOR || wire == CE_HWXBOWSHOOT)
		CL_SkipHWVolley (wire == CE_HWSHEEPINATOR);
	else
	{
		int end = CL_HWFixedEffectEnd (wire, msg_readcount, packet_size);
		if (end < 0)
			return false;	/* unknown layout */
		if (end == 0)
			msg_badread = true;
		else
			msg_readcount = end;
	}
	return !msg_badread;
}

/* These report from a network path that can repeat every frame, so each
 * distinct type is announced once per session and then stays quiet. */
static qboolean HWCL_EffectReportOnce (byte *seen, int type)
{
	if (type < 0 || type > 255 || seen[type])
		return false;
	seen[type] = 1;
	return true;
}

static qboolean HWCL_ParseStartEffect (int packet_size)
{
	static byte reported[256];
	int start = msg_readcount;
	int idx = MSG_ReadByte ();
	int wire_type = MSG_ReadByte ();
	int type = HWCL_TranslateEffectType (wire_type);
	int end;

	(void) idx;
	/* Consume the payload before deciding whether it can be drawn.  Its
	 * length follows from the wire type alone, so an effect this client has
	 * no renderer for still leaves the read cursor where the server stopped
	 * writing, and the rest of the datagram survives (GitHub #213). */
	if (!HWCL_ParseEffectPayload (wire_type, packet_size))
	{
		if (!msg_badread && HWCL_EffectReportOnce (reported, wire_type))
			Con_Printf ("HexenWorld: no payload layout for start_effect type %d, "
					"dropping the rest of the packet\n", wire_type);
		return false;
	}
	end = msg_readcount;
	if (type == CE_NONE)
	{
		if (HWCL_EffectReportOnce (reported, wire_type))
			Con_DPrintf ("HexenWorld: start_effect type %d consumed but not drawn\n",
					wire_type);
		return true;
	}
	/* Rust replaces the slot as soon as it re-reads the header. Do not
	 * dispatch a partial record. Its replay may also stop short: the wire
	 * carries all five turned bits, even for a three-bolt volley, and an
	 * allocation failure can stop the loop before its last optional block. */
	msg_readcount = start;
	CL_ParseHWEffect (type);
	msg_readcount = end;
	return true;
}

static qboolean HWCL_ParseUpdateEffect (void)
{
	static byte reported[256];
	int idx = MSG_ReadByte ();
	int wire_type = MSG_ReadByte ();

	switch (wire_type)
	{
	case CE_SCARABCHAIN:
	case CE_HWSHEEPINATOR:
	case CE_HWXBOWSHOOT:
	case CE_HWDRILLA:
		CL_UpdateHWEffect (idx, wire_type);
		return !msg_badread;
	default:
		/* PF_updateeffect (engine/h2shared/pr_cmds.c) has no default arm:
		 * every other type writes the index and the type
		 * byte and no payload at all.  So there is nothing left to consume
		 * and the datagram can carry on being read. */
		if (HWCL_EffectReportOnce (reported, wire_type))
			Con_DPrintf ("HexenWorld: update_effect type %d carries no payload, ignored\n",
					wire_type);
		return !msg_badread;
	}
}

static qboolean HWCL_ReadMultiEffectType (void)
{
	static byte reported[256];
	int type = MSG_ReadByte ();

	if (type != CE_HWRAVENPOWER)
	{
		/* SV_ParseMultiEffect (engine/rust/src/sv_effect_hw.rs) has a
		 * PR_RunError default arm, so CE_HWRAVENPOWER is the only type any
		 * HexenWorld server can put on the wire.  Anything else has no
		 * knowable payload length, which is the one case left where the
		 * rest of the packet has to go. */
		if (!msg_badread && HWCL_EffectReportOnce (reported, type))
			Con_Printf ("HexenWorld: multieffect type %d is not a HexenWorld type, "
					"dropping the rest of the packet\n", type);
		return false;
	}
	return true;
}
