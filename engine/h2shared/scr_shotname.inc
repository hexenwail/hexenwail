/* GL and software captures use the same template and numbering. The image
 * writer decides the extension and whether it needs the relative or OS path. */

#if !defined(H2W)
static cvar_t cl_screenshotname = {"cl_screenshotname", "shots/%map%_%date%_%time%", CVAR_ARCHIVE};
static const char scr_shotprefix[] = "shots/hexen";
#else
static cvar_t cl_screenshotname = {"cl_screenshotname", "shots/hw_%map%_%date%_%time%", CVAR_ARCHIVE};
static const char scr_shotprefix[] = "shots/hw";
#endif

/* Keep '/' for subdirectories, but sanitize punctuation from mod map names. */
static qboolean SCR_ExpandShotName (const char *tmpl, char *out, size_t outsize)
{
	char		stamp[24], mapbuf[MAX_QPATH];
	const char	*sub;
	size_t		n = 0;
	int		i;

	/* Split MM/DD/YYYY HH:MM:SS into two filename-safe strings. */
	Sys_DateTimeString (stamp);
	stamp[10] = '\0';
	stamp[2] = stamp[5] = stamp[13] = stamp[16] = '-';

	if (cl.worldmodel && cl.worldmodel->name[0])
		COM_FileBase (cl.worldmodel->name, mapbuf, sizeof(mapbuf));
	else
		q_strlcpy (mapbuf, "nomap", sizeof(mapbuf));

	while (*tmpl && n + 1 < outsize)
	{
		if (*tmpl == '%')
		{
			sub = NULL;
			if (!q_strncasecmp (tmpl, "%map%", 5))       { sub = mapbuf;  tmpl += 5; }
			else if (!q_strncasecmp (tmpl, "%date%", 6)) { sub = stamp;      tmpl += 6; }
			else if (!q_strncasecmp (tmpl, "%time%", 6)) { sub = stamp + 11; tmpl += 6; }
			if (sub)
			{
				size_t len = q_strlcpy (out + n, sub, outsize - n);
				if (len >= outsize - n)
					return false;
				n += len;
				continue;
			}
			/* an unrecognised %something% is copied through verbatim
			 * rather than eaten, so a typo shows up in the filename
			 * instead of silently vanishing */
		}
		out[n++] = *tmpl++;
	}
	if (*tmpl)
		return false;
	out[n] = '\0';

	for (i = 0; out[i]; i++)
	{
		char c = out[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		      (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		      c == '.' || c == '/'))
			out[i] = '_';
	}

	if (!out[0])
		q_strlcpy (out, scr_shotprefix, outsize);
	return true;
}

static qboolean SCR_ShotName (const char *ext, char *filename, char *fullpath)
{
	int	index, error;
	size_t	base;

	if (!SCR_ExpandShotName (cl_screenshotname.string, filename, FS_WRITEPATH_SIZE))
		goto too_long;
	base = strlen (filename);
	/* Keep templates relative. FS_CreatePath also disallows ".."; reject
	 * it before probing any candidate file outside the game directory. */
	if (filename[0] == '/' || filename[base - 1] == '/' || strstr (filename, ".."))
	{
		Con_Printf ("Screenshot: invalid path %s\n", filename);
		return false;
	}

	/* Try the plain name first, then _0000 to _9999 for static templates
	 * and captures within the same second. Never overwrite an earlier shot. */
	for (index = -1; index <= 9999; index++)
	{
		int len;
		if (index < 0)
			len = q_snprintf (filename + base, FS_WRITEPATH_SIZE - base, ".%s", ext);
		else
			len = q_snprintf (filename + base, FS_WRITEPATH_SIZE - base, "_%04d.%s", index, ext);
		if ((size_t)len >= FS_WRITEPATH_SIZE - base)
			goto too_long;
		FS_MakePath_BUF (FS_USERDIR, &error, fullpath, FS_WRITEPATH_SIZE, filename);
		if (error)
			goto too_long;
		if (Sys_FileType (fullpath) != FS_ENT_NONE)
			continue;
		if (FS_CreatePath (fullpath))
		{
			Con_Printf ("Screenshot: could not create path for %s\n", filename);
			return false;
		}
		return true;
	}
	Con_Printf ("Screenshot: too many files\n");
	return false;

too_long:
	Con_Printf ("Screenshot: path too long\n");
	return false;
}
