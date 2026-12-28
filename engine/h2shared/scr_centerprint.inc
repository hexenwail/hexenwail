/* Shared by gl_screen.c and screen.c, after each renderer's FindTextBreaks. */
static cvar_t con_logcenterprint = {"con_logcenterprint", "1", CVAR_ARCHIVE};
static cvar_t cl_showcrouchmsg = {"cl_showcrouchmsg", "1", CVAR_ARCHIVE};

/* FindTextBreaks indexes the raw plaque bytes. Translate Raven's '@' breaks
 * and drop M_Print's charset selects (\1..\4) only in the console copy. */
static void SCR_CenterPrintToConsole (const char *str)
{
	char	buf[sizeof(scr_centerstring)];
	size_t	n = 0;

	while (*str && n < sizeof(buf) - 1)
	{
		if (str[0] == '\\' && str[1] >= '1' && str[1] <= '4')
		{
			str += 2;
			continue;
		}

		buf[n++] = (*str == '@') ? '\n' : *str;
		str++;
	}

	/* A message ending in '@' -- or in a run of them, which is how mods
	 * space out sections -- would otherwise stack blank lines on top of the
	 * newline CON_Printf adds below. */
	while (n > 0 && buf[n - 1] == '\n')
		n--;
	buf[n] = '\0';

	if (n)
		CON_Printf (_PRINT_NONOTIFY, "%s\n", buf);
}

static void SCR_CenterPrintLogged (const char *str, qboolean log)
{
	if (!cl_showcrouchmsg.integer && strstr(str, "No room to stand up here"))
		return;

	strncpy (scr_centerstring, str, sizeof(scr_centerstring)-1);
	scr_centertime_off = scr_centertime.value;

	/* skip leading _ for line count (bottom plaque prefix) */
	FindTextBreaks(scr_centerstring[0] == '_' ?
		       scr_centerstring + 1 : scr_centerstring, 38);
	scr_center_lines = lines;

	if (log && con_logcenterprint.integer && str[0] != '_')
		SCR_CenterPrintToConsole (str);
}

void SCR_CenterPrint (const char *str)
{
	SCR_CenterPrintLogged (str, true);
}

/* The "centerprint" command (client_print.rs): jsHexen2's progs resend the bag list
 * every second and send the level-up to the console with "logprint", so
 * con_logcenterprint would fill the console with copies. */
void SCR_CenterPrintNoLog (const char *str)
{
	SCR_CenterPrintLogged (str, false);
}
