/* The inspector and GL's white wire box must agree, including when a
 * classname, think or health filter has excluded a nearer entity. */
cvar_t r_showfields = {"r_showfields", "0", CVAR_NONE};
cvar_t r_showfields_align = {"r_showfields_align", "1", CVAR_ARCHIVE};
int r_showfields_edict;

qboolean R_ShowFieldsActive (void)
{
	return r_showfields.integer && sv.active && cls.state == ca_active &&
		cls.signon == SIGNONS && !cls.demoplayback && svs.maxclients == 1 &&
		cl.maxclients == 1 && NET_IsLocalConnection (cls.netcon);
}

/* Slab intersection. Only an entry ahead of the eye beats the current
 * hit: skip boxes containing the camera (usually the player). */
static qboolean R_NearerBox (const vec3_t mins, const vec3_t maxs, float *best)
{
	float near_dist = -1e30f, far_dist = *best;
	int i;

	for (i = 0; i < 3; i++)
	{
		if (IS_NAN (mins[i]) || IS_NAN (maxs[i]))
			return false;
		if (fabsf (vpn[i]) < 1e-6f)
		{
			if (r_origin[i] < mins[i] || r_origin[i] > maxs[i])
				return false;
		}
		else
		{
			float inv = 1.0f / vpn[i];
			float t1 = (mins[i] - r_origin[i]) * inv;
			float t2 = (maxs[i] - r_origin[i]) * inv;
			if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
			if (t1 > near_dist) near_dist = t1;
			if (t2 < far_dist) far_dist = t2;
			if (near_dist > far_dist)
				return false;
		}
	}
	if (near_dist <= 0 || near_dist >= *best)
		return false;
	*best = near_dist;
	return true;
}

typedef qboolean (*edict_filter_t) (edict_t *ed);

static qboolean R_EdictBounds (edict_t *ed, vec3_t mins, vec3_t maxs, edict_filter_t filter)
{
	if (!ed || ed->free || (filter && !filter (ed)))
		return false;
	VectorAdd (ed->v.origin, ed->v.mins, mins);
	VectorAdd (ed->v.origin, ed->v.maxs, maxs);
	return !VectorCompare (mins, maxs);
}

/* Keep only the index for the HUD. The GL box pass can also request a
 * focus without enabling the single-player field inspector. */
static edict_t *R_PickEdict (qboolean boxes, edict_filter_t filter)
{
	qboolean inspect = R_ShowFieldsActive ();
	edict_t *focused = NULL;
	float best = 1e30f;
	int i;

	r_showfields_edict = 0;
	if (!inspect && !boxes)
		return NULL;
	for (i = 1; i < sv.num_edicts; i++)
	{
		vec3_t mins, maxs;
		edict_t *ed = EDICT_NUM (i);
		if (R_EdictBounds (ed, mins, maxs, filter) && R_NearerBox (mins, maxs, &best))
		{
			focused = ed;
			if (inspect)
				r_showfields_edict = i;
		}
	}
	return focused;
}
