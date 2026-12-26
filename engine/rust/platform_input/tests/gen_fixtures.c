/* SPDX-License-Identifier: GPL-2.0-or-later */
#define INPUT_IMPL "original.c"
#include "scenarios.inc"

int main (void)
{
	scenarios(stdout);
	return fflush(stdout) || ferror(stdout);
}
