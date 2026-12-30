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

/* These report from a network path that can repeat every frame, so each
 * distinct type is announced once per session and then stays quiet. */
static qboolean HWCL_EffectReportOnce (byte *seen, int type)
{
	if (type < 0 || type > 255 || seen[type])
		return false;
	seen[type] = 1;
	return true;
}

static qboolean HWCL_ParseStartEffect (const byte *packet, int packet_size)
{
	static byte reported[256];
	int idx = MSG_ReadByte ();
	int wire_type = MSG_ReadByte ();
	int type, end;

	if (msg_badread)
		return false;
	end = CL_HWEffectEnd (wire_type, packet, msg_readcount, packet_size);
	if (!end)
	{
		msg_badread = true;
		return false;
	}
	if (end < 0)
	{
		if (HWCL_EffectReportOnce (reported, wire_type))
			Con_Printf ("HexenWorld: no payload layout for start_effect type %d, "
					"dropping the rest of the packet\n", wire_type);
		return false;
	}
	type = HWCL_TranslateEffectType (wire_type);
	if (type == CE_NONE)
	{
		if (HWCL_EffectReportOnce (reported, wire_type))
			Con_DPrintf ("HexenWorld: start_effect type %d consumed but not drawn\n",
					wire_type);
	}
	else
		CL_ParseHWEffect ((byte)idx, type);
	/* Unsupported effects and partially allocated volleys still occupy
	 * the complete wire record (#213). */
	msg_readcount = end;
	return true;
}

static void HWCL_ReportIgnoredUpdate (int wire_type)
{
	static byte reported[256];
	if (HWCL_EffectReportOnce (reported, wire_type))
		Con_DPrintf ("HexenWorld: update_effect type %d carries no payload, ignored\n",
				wire_type);
}

static qboolean HWCL_CheckMultiEffect (int unknown)
{
	static byte reported[256];
	if (msg_badread)
		return false;
	if (unknown < 0)
		return true;
	if (HWCL_EffectReportOnce (reported, unknown))
		Con_Printf ("HexenWorld: multieffect type %d is not a HexenWorld type, "
				"dropping the rest of the packet\n", unknown);
	return false;
}
