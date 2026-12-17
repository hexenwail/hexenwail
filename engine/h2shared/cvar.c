/*
 * cvar.c -- dynamic variable tracking
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2008-2010  O.Sezer <sezero@users.sourceforge.net>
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

static	cvar_t	*cvar_vars;
static	char	cvar_null_string[] = "";

/*
============
Cvar_FindVar
============
*/
cvar_t *Cvar_FindVar (const char *var_name)
{
	cvar_t	*var;

	for (var = cvar_vars ; var ; var = var->next)
	{
		if (!strcmp (var_name, var->name))
			return var;
	}

	return NULL;
}

cvar_t *Cvar_FindVarAfter (const char *prev_name, unsigned int with_flags)
{
	cvar_t	*var;

	if (*prev_name)
	{
		var = Cvar_FindVar (prev_name);
		if (!var)
			return NULL;
		var = var->next;
	}
	else
		var = cvar_vars;

	// search for the next cvar matching the needed flags
	while (var)
	{
		if ((var->flags & with_flags) || !with_flags)
			break;
		var = var->next;
	}
	return var;
}

/*
============
Cvar_LockVar

used for preventing the early-read cvar values to get over-
written by the actual final read of config.cfg (which will
be the case when commandline overrides were used):  mark
them as locked until Host_Init() completely finishes its job.
this is a temporary solution until we adopt a better init
sequence employing the +set arguments like those in quake2/3.
============
*/
void Cvar_LockVar (const char *var_name)
{
	cvar_t	*var = Cvar_FindVar (var_name);
	if (var)
		var->flags |= CVAR_LOCKED;
}

void Cvar_UnlockVar (const char *var_name)
{
	cvar_t	*var = Cvar_FindVar (var_name);
	if (var)
		var->flags &= ~CVAR_LOCKED;
}

void Cvar_UnlockAll (void)
{
	cvar_t	*var;

	for (var = cvar_vars ; var ; var = var->next)
	{
		var->flags &= ~CVAR_LOCKED;
	}
}

/*
============
Cvar_VariableValue
============
*/
float	Cvar_VariableValue (const char *var_name)
{
	cvar_t	*var;

	var = Cvar_FindVar (var_name);
	if (!var)
		return 0;
	return atof (var->string);
}


/*
============
Cvar_VariableString
============
*/
const char *Cvar_VariableString (const char *var_name)
{
	cvar_t *var;

	var = Cvar_FindVar (var_name);
	if (!var)
		return cvar_null_string;
	return var->string;
}


static qboolean	cvar_config_dirty;

void Cvar_MarkConfigDirty (void)
{
	cvar_config_dirty = true;
}

qboolean Cvar_ConfigDirty (void)
{
	return cvar_config_dirty;
}

void Cvar_ConfigWritten (void)
{
	cvar_config_dirty = false;
}

void Cvar_SetQuick (cvar_t *var, const char *value)
{
	if (var->flags & (CVAR_ROM|CVAR_LOCKED))
		return;
	if (!(var->flags & CVAR_REGISTERED))
		return;

	if (!var->string)
		var->string = Z_Strdup (value);
	else
	{
		size_t	len;

	// If no change, then DON'T do anything at all.
	// Some, if not all, of the cvar callbacks may
	// actually rely on this behavior!!!
		if (!strcmp(var->string, value))
			return;

		var->flags |= CVAR_CHANGED;
	// Below the no-change return, so a redundant set does not mark the
	// config stale.  Above the callback, because a callback is free to
	// set further cvars and each of those marks itself.  uhexen2-ghv0
		if (var->flags & CVAR_ARCHIVE)
			Cvar_MarkConfigDirty ();
		len = strlen (value);
		if (len != strlen(var->string))
		{
			Z_Free ((void *)var->string);
			var->string = (char *) Z_Malloc (len + 1, Z_MAINZONE);
		}
		memcpy ((char *)var->string, value, len + 1);
	}

	var->value = atof (var->string);
	var->integer = (int) var->value;

	if (var->callback)
		var->callback (var);
}

void Cvar_SetValueQuick (cvar_t *var, const float value)
{
	char	val[32], *ptr = val;

	if (value == (float)((int)value))
		q_snprintf (val, sizeof(val), "%i", (int)value);
	else
	{
		q_snprintf (val, sizeof(val), "%f", value);
		// kill trailing zeroes
		while (*ptr)
			ptr++;
		while (--ptr > val && *ptr == '0' && ptr[-1] != '.')
			*ptr = '\0';
	}

	Cvar_SetQuick (var, val);
}

/*
============
Cvar_Set
============
*/
void Cvar_Set (const char *var_name, const char *value)
{
	cvar_t		*var;

	var = Cvar_FindVar (var_name);
	if (!var)
	{	// there is an error in C code if this happens
		Con_Printf ("%s: variable %s not found\n", __thisfunc__, var_name);
		return;
	}

	Cvar_SetQuick (var, value);
}

/*
============
Cvar_SetValue
============
*/
void Cvar_SetValue (const char *var_name, const float value)
{
	char	val[32], *ptr = val;

	if (value == (float)((int)value))
		q_snprintf (val, sizeof(val), "%i", (int)value);
	else
	{
		q_snprintf (val, sizeof(val), "%f", value);
		// kill trailing zeroes
		while (*ptr)
			ptr++;
		while (--ptr > val && *ptr == '0' && ptr[-1] != '.')
			*ptr = '\0';
	}

	Cvar_Set (var_name, val);
}


/*
============
Cvar_SetROM
============
*/
void Cvar_SetROM (const char *var_name, const char *value)
{
	cvar_t *var = Cvar_FindVar (var_name);
	if (var)
	{
		var->flags &= ~CVAR_ROM;
		Cvar_SetQuick (var, value);
		var->flags |= CVAR_ROM;
	}
}


/*
============
Cvar_SetValueROM
============
*/
void Cvar_SetValueROM (const char *var_name, const float value)
{
	cvar_t *var = Cvar_FindVar (var_name);
	if (var)
	{
		var->flags &= ~CVAR_ROM;
		Cvar_SetValueQuick (var, value);
		var->flags |= CVAR_ROM;
	}
}


/*
============
Cvar_RegisterVariable

Adds a freestanding variable to the variable list.
============
*/
void Cvar_RegisterVariable (cvar_t *variable)
{
	char	value[512];
	qboolean	set_rom;

// first check to see if it has already been defined
	if (Cvar_FindVar (variable->name))
	{
		Con_Printf ("Can't register variable %s, already defined\n", variable->name);
		return;
	}

// check for overlap with a command
	if (Cmd_Exists (variable->name))
	{
		Con_Printf ("%s: %s is a command\n", __thisfunc__, variable->name);
		return;
	}

// link the variable in
	variable->next = cvar_vars;
	cvar_vars = variable;
	variable->flags |= CVAR_REGISTERED;

// copy the value off, because future sets will Z_Free it
	q_strlcpy (value, variable->string, sizeof(value));
	variable->string = NULL;

// remember it, so resetcfg/resetall have somewhere to go back to.  Z_Strdup
// rather than keeping the caller's pointer: most are string literals and would
// be fine, but a few cvars are registered from generated names.
	variable->default_string = Z_Strdup (value);

	if (!(variable->flags & CVAR_CALLBACK))
		variable->callback = NULL;

// set it through the function to be consistent
	set_rom = (variable->flags & CVAR_ROM);
	variable->flags &= ~CVAR_ROM;
	Cvar_SetQuick (variable, value);
	if (set_rom)
		variable->flags |= CVAR_ROM;
}

/*
============
Cvar_SetCallback

Set a callback function to the var
============
*/
/*
============
Cvar_Reset

Restore one cvar to the value its declaration carried.
============
*/
void Cvar_Reset (const char *name)
{
	cvar_t	*var = Cvar_FindVar (name);

	if (!var)
	{
		Con_Printf ("Cvar_Reset: variable %s not found\n", name);
		return;
	}
	if (!var->default_string)
		return;		/* registered before defaults were captured */

	Cvar_SetQuick (var, var->default_string);
}

/*
============
Cvar_HasValue

Compare numerically when both sides parse as numbers, so `cycle r_scale 1 2`
still matches a cvar currently reading "1.000".  Fall back to a textual
compare for the string cvars, where "1.0" and "1" are genuinely different.
============
*/
qboolean Cvar_HasValue (const cvar_t *var, const char *value)
{
	char	*endvar, *endval;
	double	a, b;

	if (!var || !value)
		return false;

	a = strtod (var->string, &endvar);
	b = strtod (value, &endval);

	if (endvar != var->string && *endvar == 0 && endval != value && *endval == 0)
		return a == b;

	return !strcmp (var->string, value);
}

/*
============
Cvar_Cycle_f

cycle/cycleback <cvar> <value> [value ...]
============
*/
static void Cvar_Cycle_f (void)
{
	int		i;
	cvar_t	*var;

	if (Cmd_Argc() < 3)
	{
		Con_Printf ("%s <cvar> <value list>: cycle a cvar through a list of values\n", Cmd_Argv(0));
		return;
	}

	var = Cvar_FindVar (Cmd_Argv(1));
	if (!var)
	{
		Con_Printf ("Cvar \"%s\" not found\n", Cmd_Argv(1));
		return;
	}

	/* Find where we are in the list and step off it.  A list that repeats a
	 * value sticks on the first copy; upstream has the same hole and it is not
	 * worth the ambiguity of guessing which one was meant. */
	if (!q_strcasecmp (Cmd_Argv(0), "cycle"))
	{
		for (i = 2; i < Cmd_Argc(); i++)
			if (Cvar_HasValue (var, Cmd_Argv(i)))
				break;
		if (++i >= Cmd_Argc())
			i = 2;
	}
	else
	{
		for (i = Cmd_Argc() - 1; i >= 2; i--)
			if (Cvar_HasValue (var, Cmd_Argv(i)))
				break;
		if (--i < 2)
			i = Cmd_Argc() - 1;
	}

	Cvar_SetQuick (var, Cmd_Argv(i));
}

/*
============
Cvar_Inc_f

inc <cvar> [amount]
============
*/
static void Cvar_Inc_f (void)
{
	switch (Cmd_Argc())
	{
	case 2:
		Cvar_SetValue (Cmd_Argv(1), Cvar_VariableValue(Cmd_Argv(1)) + 1);
		break;
	case 3:
		Cvar_SetValue (Cmd_Argv(1), Cvar_VariableValue(Cmd_Argv(1)) + atof(Cmd_Argv(2)));
		break;
	default:
		Con_Printf ("inc <cvar> [amount] : increment a cvar\n");
		break;
	}
}

/*
============
Cvar_Toggle_f

`toggle <cvar>` -- zero becomes 1, anything else becomes 0.

The one command in this family we never had, and the one most likely to be in
somebody's config: `bind x "toggle r_wateralpha"` is how a mod or a player
writes a switch, and without it that bind silently did nothing.  Found by
inventory-diffing Ironwail's cvar.c command set against ours rather than by
diffing commit logs -- it predates any window we have compared.  uhexen2-a5nn.24.
============
*/
static void Cvar_Toggle_f (void)
{
	switch (Cmd_Argc())
	{
	case 2:
		if (Cvar_VariableValue (Cmd_Argv(1)))
			Cvar_Set (Cmd_Argv(1), "0");
		else
			Cvar_Set (Cmd_Argv(1), "1");
		break;
	default:
		Con_Printf ("toggle <cvar> : toggle a cvar between 0 and 1\n");
		break;
	}
}

/*
============
Cvar_Reset_f

`reset <cvar>` -- the single-cvar form of resetall, which we had without it.
Cvar_Reset itself has been here all along; only the way to reach it from the
console was missing.  uhexen2-a5nn.24.
============
*/
static void Cvar_Reset_f (void)
{
	switch (Cmd_Argc())
	{
	case 2:
		Cvar_Reset (Cmd_Argv(1));
		break;
	default:
		Con_Printf ("reset <cvar> : reset a cvar to its default value\n");
		break;
	}
}

static void Cvar_ResetAll_f (void)
{
	cvar_t	*var;

	for (var = cvar_vars; var; var = var->next)
		Cvar_Reset (var->name);
}

static void Cvar_ResetCfg_f (void)
{
	cvar_t	*var;

	for (var = cvar_vars; var; var = var->next)
		if (var->flags & CVAR_ARCHIVE)
			Cvar_Reset (var->name);
}

void Cvar_Init (void)
{
	Cmd_AddCommand ("cycle", Cvar_Cycle_f);
	Cmd_AddCommand ("cycleback", Cvar_Cycle_f);
	Cmd_AddCommand ("inc", Cvar_Inc_f);
	Cmd_AddCommand ("toggle", Cvar_Toggle_f);	/* uhexen2-a5nn.24 */
	Cmd_AddCommand ("reset", Cvar_Reset_f);		/* uhexen2-a5nn.24 */
	Cmd_AddCommand ("resetall", Cvar_ResetAll_f);
	Cmd_AddCommand ("resetcfg", Cvar_ResetCfg_f);
}

void Cvar_SetCallback (cvar_t *var, cvarcallback_t func)
{
	var->callback = func;
	if (func)
		var->flags |= CVAR_CALLBACK;
	else	var->flags &= ~CVAR_CALLBACK;
}

/*
============
Second spellings.

The structural fact behind most of the Ironwail parity queue is that this
engine and the Quake-lineage engines it is compared against name the SAME
setting differently, so a config or a mod written for one of them sets a name
that exists nowhere here and nothing happens.  gl_vidsdl.c does the vid_*
family by hand because vid_fullscreen + vid_desktopfullscreen over the
tri-state vid_config_fscr is not a 1:1 mapping and no facility could express
it.  The 1:1 ones are these.  uhexen2-a5nn.32
============
*/
/* 54 in the GL client: #808's 14 and the 40 jsHexen2 names of #809's
 * shine, overlay and chrome cvars.  cvar.rs keeps the same number. */
#define MAX_CVAR_ALIASES	64

typedef struct {
	cvar_t		*alias;
	cvar_t		*target;
	cvarcallback_t	target_callback;	/* the target's own, chained below ours */
} cvaralias_t;

static cvaralias_t	cvar_aliases[MAX_CVAR_ALIASES];
static int		num_cvar_aliases;

static cvaralias_t *Cvar_FindAlias (const cvar_t *var)
{
	int	i;

	for (i = 0; i < num_cvar_aliases; i++)
	{
		if (cvar_aliases[i].alias == var || cvar_aliases[i].target == var)
			return &cvar_aliases[i];
	}

	return NULL;
}

static void Cvar_AliasCallback (cvar_t *var)
{
	cvaralias_t	*a = Cvar_FindAlias (var);

	if (!a)
		return;

	/* Not a recursion hazard: Cvar_SetQuick returns without touching the
	 * callback when the value is already what it is being set to, so the
	 * mirror bottoms out on the first hop back. */
	if (var == a->alias)
	{
		Cvar_SetQuick (a->target, var->string);
	}
	else
	{
		Cvar_SetQuick (a->alias, var->string);
		/* Chained rather than replaced.  Aliasing a cvar that already had
		 * a callback must not silently stop it firing -- that failure is
		 * invisible at the console, where both names would still read
		 * back correctly while whatever the callback did stopped
		 * happening. */
		if (a->target_callback)
			a->target_callback (var);
	}
}

/*
============
Cvar_RegisterAlias

Register `alias` as a second spelling of `target`: both names exist, both read
back the same value, and setting either sets both.  `target` must already be
registered; `alias` must not be.

The alias is forced CVAR_NONE whatever the caller's initializer said, so
config.cfg carries exactly one name for the setting.  Which one that is stays
the target's business.
============
*/
void Cvar_RegisterAlias (cvar_t *alias, cvar_t *target)
{
	cvaralias_t	*a;

	if (!(target->flags & CVAR_REGISTERED))
	{
		Con_Printf ("%s: %s is not registered\n", __thisfunc__, target->name);
		return;
	}
	if (Cvar_FindAlias (target) || Cvar_FindAlias (alias))
	{
		/* Refused rather than supported: a chain would make the ping-pong
		 * above ambiguous, and two spellings is the problem to solve, not
		 * a thing to have more of. */
		Con_Printf ("%s: %s is already aliased\n", __thisfunc__, target->name);
		return;
	}
	if (num_cvar_aliases == MAX_CVAR_ALIASES)
	{
		Con_Printf ("%s: too many cvar aliases\n", __thisfunc__);
		return;
	}

	alias->flags &= ~CVAR_ARCHIVE;
	/* Seeded from the target's DEFAULT, not its current value, so that
	 * resetall and resetcfg send both names to the same place.  Cvar_Set
	 * below then brings it to the target's current value. */
	alias->string = target->default_string;
	Cvar_RegisterVariable (alias);
	if (!(alias->flags & CVAR_REGISTERED))
		return;		/* name clash: Cvar_RegisterVariable already said so */

	a = &cvar_aliases[num_cvar_aliases++];
	a->alias = alias;
	a->target = target;
	a->target_callback = target->callback;

	Cvar_SetCallback (alias, Cvar_AliasCallback);
	Cvar_SetCallback (target, Cvar_AliasCallback);

	Cvar_SetQuick (alias, target->string);
}

/*
============
Cvar_Command

Handles variable inspection and changing from the console
============
*/
qboolean	Cvar_Command (void)
{
	cvar_t			*v;

// check variables
	v = Cvar_FindVar (Cmd_Argv(0));
	if (!v)
		return false;

// perform a variable print or set
	if (Cmd_Argc() == 1)
	{
		Con_Printf ("\"%s\" is \"%s\"\n", v->name, v->string);
		return true;
	}

	Cvar_Set (v->name, Cmd_Argv(1));
	return true;
}

/*
============
Cvar_MoveToFront
============
*/
void Cvar_MoveToFront (const char *name)
{
	cvar_t	*var, *next;

	for (var = cvar_vars; var; var = var->next)
	{
		next = var->next;
		if (next && !strcmp(name, next->name))
		{
			// remove from the list
			var->next = next->next;
			// move to the front
			next->next = cvar_vars;
			cvar_vars = next;
			break;
		}
	}
}


/*
============
Cvar_WriteVariables

Writes lines containing "set variable value" for all variables
with the archive flag set to true.
============
*/
void Cvar_WriteVariables (FILE *f)
{
	cvar_t	*var;

	for (var = cvar_vars ; var ; var = var->next)
	{
		if (var->flags & CVAR_ARCHIVE)
			fprintf (f, "%s \"%s\"\n", var->name, var->string);
	}
}

