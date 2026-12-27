/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>

void ParseTest_Run(FILE *out, int mode);

int main(int argc, char **argv)
{
	(void)argv;
	ParseTest_Run(stdout, argc > 1);
	return fclose(stdout) != 0;
}
