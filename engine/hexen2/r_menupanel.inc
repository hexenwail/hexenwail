/* In-view mod menus for both renderers.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
cvar_t	r_menupanel_dist = {"r_menupanel_dist", "24", CVAR_ARCHIVE};
cvar_t	r_menupanel_lift = {"r_menupanel_lift", "0.1", CVAR_ARCHIVE};

/* Shadows of Chaos's Menu_Project places a 32-unit-wide panel just 12
 * units ahead at default FOV (25.5 - 0.15 * fov), clipping both margins.
 * Only move flat, fullbright aliases close to the eye and nearly straight
 * ahead. Never pull them closer. Pass NULL for a detection-only query. */
static qboolean R_MenuPanelOrigin (const entity_t *e, vec3_t out)
{
	vec3_t	d;
	float	depth, dist, fwd;

	if (r_menupanel_dist.value <= 0 || (e->drawflags & MLS_MASKIN) != MLS_FULLBRIGHT)
		return false;
	if (!e->model || e->model->type != mod_alias)
		return false;

	/* gl_model.c adds 10 units at each end of the MDL bounds;
	 * model.c stores the decoded vertex extents without padding. */
	depth = e->model->maxs[0] - e->model->mins[0];
#ifdef GLQUAKE
	depth -= 20.0f;
#endif
	if (depth > 1.0f)
		return false;

	VectorSubtract (e->origin, r_refdef.vieworg, d);
	dist = VectorLength (d);
	if (dist < 0.01f || dist > 32.0f || dist >= r_menupanel_dist.value)
		return false;
	fwd = DotProduct (d, vpn);
	if (fwd <= 0 || fabs (DotProduct (d, vright)) > 0.5f * fwd ||
	    fabs (DotProduct (d, vup)) > 0.5f * fwd)
		return false;
	if (!out)
		return true;

	/* Pin to this frame's view axis, not the server tick's direction:
	 * the difference includes view bob and mouse movement. Leave the
	 * model's orientation to the mod. */
	VectorMA (r_refdef.vieworg, r_menupanel_dist.value, vpn, out);
	if (r_menupanel_lift.value != 0)
	{
		/* One screen height at unit distance. Software already computed
		 * this for its projection, including the pixel aspect ratio. */
#ifdef GLQUAKE
		float height = 2.0f * (float)tan (r_refdef.fov_y * M_PI / 360.0);
#else
		float height = verticalFieldOfView;
#endif
		float lift = r_menupanel_dist.value * height * r_menupanel_lift.value;
		VectorMA (out, lift, vup, out);
	}
	return true;
}
