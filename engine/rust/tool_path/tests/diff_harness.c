// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

#include "q_stdinc.h"
#include "pathutil.h"
#include "qdir.h"

static void parts(const char *input)
{
	static const size_t sizes[] = { 1, 2, 5, 32 };
	static void (*const extract[])(const char *, char *, size_t) = {
		ExtractFilePath, ExtractFileBase, ExtractFileExtension
	};
	char path[64], out[34];
	const char *ext = FileGetExtension(input);
	if (*ext && ext != input + strlen(input) - strlen(ext))
		exit(2);
	printf("%s: extension=%s", input, ext);
	strcpy(path, input);
	StripFilename(path);
	printf(" dir=%s", path);
	strcpy(path, input);
	StripExtension(path);
	printf(" stem=%s", path);
	strcpy(path, input);
	DefaultExtension(path, ".bsp", sizeof(path));
	printf(" default=%s", path);
	strcpy(path, input);
	DefaultPath(path, "base/", sizeof(path));
	printf(" absolute=%s\n", path);
	for (size_t i = 0; i < sizeof(extract) / sizeof(extract[0]); ++i) {
		for (size_t j = 0; j < sizeof(sizes) / sizeof(sizes[0]); ++j) {
			memset(out, '#', sizeof(out));
			extract[i](input, out + 1, sizes[j]);
			// Include the terminator, unfilled bytes and both guard bytes.
			fwrite(out, 1, sizeof(out), stdout);
		}
	}
}

static int paths(void)
{
	static const char *const names[] = {
		"", "/", "x", ".", "..", "a.", ".foo", "x/.foo", "a.b.",
		"x.y/z", "dir.v1/test.multi.hc", "x.y/", "//", "foo//bar/",
		"/abs/x.map", "d:foo", "\\foo", "d:\\a.b\\file", "\377/\376.\375"
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
		parts(names[i]);

	char full[MAX_OSPATH + 1];
	memset(full, 'x', MAX_OSPATH - 1);
	full[MAX_OSPATH - 1] = 0;
	DefaultPath(full, "!", sizeof(full));
	printf("\nmax path: %c %zu\n", full[0], strlen(full));

	// qfiles and genmodel call this with an empty string from the game dir.
	SetQdirFromPath("");
	char *arg = ExpandArg("model.hc");
	char *expanded = ExpandPathAndArchive("data1/does-not-exist");
	printf("arg=%s expanded=%s\n", arg, expanded);
	if (arg == expanded || arg != ExpandArg("/abs/file") || expanded != ExpandPath("/abs/map"))
		return 2;
	printf("arg=%s expanded=%s\n", arg, expanded);
	archive = true;
	strcpy(archivedir, "archive");
	printf("copied=%s\n", ExpandPathAndArchive("data1/source.dat"));
	SetQdirFromPath("/old/h2mp/data1/a/H2Mp/portals/maps/level.map");
	printf("root=%s game=%s\n", qdir, gamedir);
	SetQdirFromPath("/prefixh2mp_foo/file");
	printf("root=%s game=%s\n", qdir, gamedir);
	return 0;
}

// Run each fatal case in its own process so the real COM_Error prints the
// caller and exits, without unwinding or longjmp through Rust.
int main(int argc, char **argv)
{
	if (argc == 1)
		return paths();
	char big[MAX_OSPATH + 1], small[5] = "name";
	memset(big, 'x', sizeof(big) - 1);
	big[sizeof(big) - 1] = 0;
	const char *mode = argv[1];
	if (!strcmp(mode, "extension")) DefaultExtension(small, ".x", sizeof(small));
	if (!strcmp(mode, "temp")) DefaultPath(big, "", sizeof(big));
	if (!strcmp(mode, "base")) DefaultPath(small, "base/", sizeof(small));
	if (!strcmp(mode, "append")) DefaultPath(small, "/", sizeof(small));
	if (!strcmp(mode, "unset")) ExpandPath("/absolute");
	if (!strcmp(mode, "missing")) SetQdirFromPath("/data1/h2mp");
	if (!strcmp(mode, "no-game")) SetQdirFromPath("/h2mp/file");
	if (!strcmp(mode, "cwd")) SetQdirFromPath(big);
	if (!strcmp(mode, "arg-rel")) ExpandArg(big);
	if (!strcmp(mode, "arg-abs")) { big[0] = '/'; ExpandArg(big); }
	strcpy(qdir, "/root/");
	if (!strcmp(mode, "path-rel")) ExpandPath(big);
	if (!strcmp(mode, "path-abs")) { big[0] = '/'; ExpandPath(big); }
	if (!strcmp(mode, "archive")) {
		archive = true;
		memset(archivedir, 'a', sizeof(archivedir) - 1);
		ExpandPathAndArchive("map");
	}
	return 2;
}
