/* Shared by gl_screen.c and screen.c. The rasterizer supports a narrower
 * FOV range, but view and zoom must stay inside the same bounds. */
static cvar_t scr_zoomfov = {"zoom_fov", "30", CVAR_ARCHIVE};
static cvar_t scr_zoomspeed = {"zoom_speed", "8", CVAR_ARCHIVE};

static void SCR_ClampFov (cvar_t *fov, float maximum)
{
	if (fov->value < 10)
		Cvar_SetValueQuick (fov, 10);
	else if (fov->value > maximum)
		Cvar_SetValueQuick (fov, maximum);
}

/*
====================
SCR_ZoomedFov

The unadapted (4:3) field of view this frame renders with: fov, eased
toward zoom_fov by +zoom.  The one place that blend is computed, so the
view and the input scale below cannot disagree about it.
====================
*/
static float SCR_ZoomedFov (void)
{
	float zoom = cl.zoom;
	zoom = zoom * zoom * (3.f - 2.f * zoom);	/* smoothstep */
	return scr_fov.value + (scr_zoomfov.value - scr_fov.value) * zoom;
}

/*
====================
SCR_ZoomFovScale

Ironwail's IN_FovScale (Quake/in_sdl.c): how much narrower the view is
than fov, as tan(zoomed/2) / tan(fov/2).  1 when not zoomed.  Mouse and
gyro turning multiply by it, so a zoomed view turns proportionally
slower and the crosshair tracks the same target at the same hand speed.
Ironwail does not apply it to the look stick, and neither do we.  #766
====================
*/
float SCR_ZoomFovScale (void)
{
	float base = scr_fov.value, zoomed = SCR_ZoomedFov ();

	/* inside (0, 180) both tangents are finite and positive */
	if (base <= 0.f || base >= 180.f || zoomed <= 0.f || zoomed >= 180.f)
		return 1.f;
	return tanf (zoomed * (float)(M_PI / 360.0)) / tanf (base * (float)(M_PI / 360.0));
}


static void SCR_ToggleZoom_f (void)
{
	if (cl.zoomdir)
		cl.zoomdir = -cl.zoomdir;
	else
		cl.zoomdir = cl.zoom > 0.5f ? -1.f : 1.f;
}

static void SCR_ZoomDown_f (void)
{
	cl.zoomdir = 1.f;
}

static void SCR_ZoomUp_f (void)
{
	cl.zoomdir = -1.f;
}

static void SCR_UpdateZoom (void)
{
	float speed, delta;

	if (!cl.zoomdir || cl.time == cl.oldtime)
		return;

	speed = scr_zoomspeed.value > 0.f ? scr_zoomspeed.value : 1e6f;
	delta = cl.zoomdir * speed * (float)(cl.time - cl.oldtime);
	cl.zoom += delta;
	if (cl.zoom >= 1.f)
	{
		cl.zoom = 1.f;
		cl.zoomdir = 0.f;
	}
	else if (cl.zoom <= 0.f)
	{
		cl.zoom = 0.f;
		cl.zoomdir = 0.f;
	}
	vid.recalc_refdef = 1;
}
