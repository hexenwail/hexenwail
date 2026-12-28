/* SPDX-License-Identifier: GPL-2.0-or-later
 * The C driver owns the nested file operations and their fatal exits. */
#ifdef SERVERONLY
#define SAVE_CLIENT 0
#else
#define SAVE_CLIENT 1
#endif

static void RestoreClients (int mode)
{
	if (LoadGamestate (NULL, NULL, 1) != 0)
		return;
#ifdef VM_CALLBACKS
	extern int Host_TryReenterClients (int, double, int);
	if (Host_TryReenterClients (mode, old_svtime, SAVE_CLIENT))
		return;
#else
	Host_ReenterClients (mode, old_svtime, SAVE_CLIENT);
#endif
	SaveGamestate (true);
}
