/* Draw on the same canvas as the readouts, after they have reserved their
 * rows. Keep the four-pixel backing inside the canvas too: software writes
 * directly to the framebuffer. */
#define SHOWFIELDS_MAX_LINES 40

static void SCR_DrawShowFields (const scr_readouts_t *corner, int height)
{
	char lines[SHOWFIELDS_MAX_LINES][64];
	edict_t *ed;
	int i, n = 0, nfd, widest;
	int bottom = corner->bottom, width = corner->right;
	int x = 4, y, columns, limit;

	if (!R_ShowFieldsActive () || r_showfields_edict <= 0 || r_showfields_edict >= sv.num_edicts)
		return;
	ed = EDICT_NUM (r_showfields_edict);
	if (!ed || ed->free)
		return;

	/* Aim through the 3D viewport, not the full canvas: the status bar
	 * can reserve some of the screen, and GL's info canvas can be scaled. */
	if (!r_showfields_align.integer)
		x = (int)(((int64_t)scr_vrect.x + scr_vrect.width/2) * width / vid.width) + 8;
	columns = q_min ((int)sizeof(lines[0]) - 1, (width - x - 8) / 8);
	limit = q_min (SHOWFIELDS_MAX_LINES, (bottom - 8) / 8);
	if (columns < 3 || limit < 1)
		return;

	widest = q_snprintf (lines[n++], columns + 1, "edict %d", r_showfields_edict);
	if (widest > columns)
		return;
	nfd = ED_NumFieldDefs ();
	for (i = 1; i < nfd; i++)
	{
		ddef_t *d = ED_FieldDefAt (i);
		const char *name, *val;

		if (!d)
			continue;
		/* The same omissions as ED_Print. Consume the static value
		 * buffer before asking for the next field. */
		val = ED_FieldValueString (ed, d);
		if (!val)
			continue;
		if (n == limit)
			break;	/* only mark truncation for another visible field */
		name = PR_GetString (d->s_name);
		if (name)
		{
			int len = q_snprintf (lines[n], columns + 1, "%s %s", name, val);
			/* A clipped number must not look like a different value. */
			if (len > columns)
			{
				memcpy (lines[n] + columns - 3, "...", 3);
				len = columns;
			}
			widest = q_max (widest, len);
			n++;
		}
	}

	if (r_showfields_align.integer)
		x = width - widest * 8 - 8;
	if (x - 4 < corner->bar_right && bottom > corner->bar_top)
		bottom = corner->bar_top;
	limit = (bottom - 8) / 8;
	if (limit < 1)
		return;
	if (n > limit || i < nfd)
	{
		n = q_min (n, limit);
		if (n > 1)
			q_snprintf (lines[n - 1], columns + 1, "...");
	}
	y = q_max (4, bottom - n * 8 - 8);
	if (!r_showfields_align.integer)
	{
		int center = (int)(((int64_t)scr_vrect.y + scr_vrect.height/2) * height / vid.height);
		y = q_min (y, center);
	}

#if defined(WEBSOFT)
	/* The next 3D refresh won't erase pixels in a reduced view's margins. */
	if (x - 4 < scr_vrect.x || x + widest * 8 + 4 > scr_vrect.x + scr_vrect.width ||
	    y - 4 < scr_vrect.y || y + n * 8 + 4 > scr_vrect.y + scr_vrect.height)
		scr_fullupdate = 0;
#endif
	Draw_FillAlpha (x - 4, y - 4, widest * 8 + 8, n * 8 + 8,
			0.0f, 0.0f, 0.0f, 0.5f);
	for (i = 0; i < n; i++)
		Draw_String (x, y + i * 8, lines[i]);
}
