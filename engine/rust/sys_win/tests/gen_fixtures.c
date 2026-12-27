/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "process.h"

#define _WIN32
#include "original_cmdline.c"
#undef _WIN32

int main(int argc, char **argv)
{
	assert(argc == 2);
	run(argv[1]);
}
