/* SPDX-License-Identifier: GPL-2.0-or-later
 * File-service results frozen from utils/common/util_io.c. Run in an empty
 * scratch directory; every failure scenario runs in its own process.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "q_stdinc.h"
#include "arch_def.h"
#include "util_io.h"
#include <assert.h>

static void check_file (const char *name, const byte *bytes, int length)
{
	void *data;
	assert(Q_FileType(name) == FS_ENT_FILE);
	assert(Q_filesize(name) == length);
	assert(LoadFile(name, &data) == length);
	assert(!memcmp(data, bytes, length));
	assert(((byte *)data)[length] == 0);
	free(data);
}

static void files (void)
{
	char cwd[MAX_OSPATH], path[MAX_OSPATH];
	char part[] = "pak/sub/part.bin", shortfile[] = "pak/short.bin";
	byte bytes[8192 + 17];
	FILE *f;
	size_t i;

	Q_getwd(cwd, sizeof(cwd), false);
	Q_getwd(path, sizeof(path), true);
#ifdef PLATFORM_WINDOWS
	strcat(cwd, "\\");
#else
	strcat(cwd, "/");
#endif
	assert(!strcmp(path, cwd));
	for (i = 0; i < sizeof(bytes); i++)
		bytes[i] = (byte)(i * 17);
	SaveFile("source", bytes, sizeof(bytes));
	assert(Q_CopyFile("source", "archive/a/copy.bin") == 0);
	check_file("archive/a/copy.bin", bytes, sizeof(bytes));
	assert(Q_FileType("archive/a") == FS_ENT_DIRECTORY);
	assert(Q_filesize("archive/a") == -1);
	assert(Q_rename("source", "input") == 0);
	assert(Q_FileType("source") == FS_ENT_NONE && Q_filesize("source") == -1);

	f = SafeOpenRead("input");
	assert(fseek(f, 3, SEEK_SET) == 0);
	assert(Q_filelength(f) == sizeof(bytes) && ftell(f) == 3);
	assert(Q_WriteFileFromHandle(f, part, 8193) == 0);
	assert(ftell(f) == 8196 && !strcmp(part, "pak/sub/part.bin"));
	check_file(part, bytes + 3, 8193);
	/* Short reads consume the tail but never write an incomplete block. */
	rewind(f);
	assert(Q_WriteFileFromHandle(f, shortfile, sizeof(bytes) + 1) == 1);
	assert(feof(f) && ftell(f) == sizeof(bytes));
	check_file(shortfile, bytes, 8192);
	fclose(f);
	assert(Q_unlink(part) == 0 && Q_unlink(part) == -1);
	assert(Q_rmdir("pak/sub") == 0 && Q_rmdir("pak/sub") == -1);
	SaveFile("empty", bytes, 0);
	check_file("empty", bytes, 0);
}

static void search (void)
{
	char dir[] = "find/", pattern[] = "*.lmp";
	const char *name;
	int first = 0, second = 0;

	Q_mkdir(dir);
	Q_mkdir(dir);
	Q_mkdir("find/skip.lmp");
	SaveFile("find/a.lmp", "a", 1);
	SaveFile("find/b.lmp", "b", 1);
	SaveFile("find/other", "c", 1);
	assert(!Q_FindFirstFile("missing", pattern));
	name = Q_FindFirstFile(dir, pattern);
	/* The caller may reuse its buffers before the next match. */
	dir[0] = pattern[0] = '\0';
	while (name) {
		if (!strcmp(name, "a.lmp")) first++;
		else if (!strcmp(name, "b.lmp")) second++;
		else assert(0);
		name = Q_FindNextFile();
	}
	assert(first == 1 && second == 1);
	Q_FindClose();
	assert(!Q_FindNextFile());
	assert(!Q_FindFirstFile("find", "skip.lmp"));
	Q_FindClose();
}

int main (int argc, char **argv)
{
	byte b;
	if (argc == 1) {
		files();
		search();
		return 0;
	}
	if (!strcmp(argv[1], "nested")) {
		Q_FindFirstFile(".", "*");
		Q_FindFirstFile(".", "*");
	} else if (!strcmp(argv[1], "short")) {
		SafeRead(SafeOpenRead("empty"), &b, 1);
	} else if (!strcmp(argv[1], "copy")) {
		Q_CopyFile("absent", "a/b");
	} else if (!strcmp(argv[1], "cwd")) {
		char dir[1];
		Q_getwd(dir, sizeof(dir), true);
	}
	return 2; /* COM_Error must have exited with status 1. */
}
