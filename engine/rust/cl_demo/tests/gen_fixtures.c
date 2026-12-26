/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Link the original demo implementation with its native file, message
 * and path helpers. Neither client layout links Rust in this generator. */
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char *DemoTest_Run(int, const char *, const unsigned char *, size_t, size_t *);
extern double DemoTest_Bench(void);

static void emit(int file, const char *scenario, const unsigned char *data, size_t cut)
{
	size_t size;
	char *log = DemoTest_Run(file, scenario, data, cut, &size);
	uint64_t digest = UINT64_C(14695981039346656037);
	for (size_t i = 0; i < size; i++)
		digest = (digest ^ (unsigned char)log[i]) * UINT64_C(1099511628211);
	if (data) {
		printf(" %016" PRIx64, digest);
	} else {
		printf("run %d %s %zu %016" PRIx64 "\n", file, scenario, size, digest);
	}
	free(log);
}

int main(int argc, char **argv)
{
	assert(argc >= 8);
	for (int file = 0; file < 2; file++) {
		emit(file, "commands", NULL, 0);
		emit(file, "record", NULL, 0);
		for (int i = 1; i < argc; i++) {
			unsigned char data[1024];
			FILE *f = fopen(argv[i], "rb");
			assert(f);
			size_t n = fread(data, 1, sizeof(data), f);
			assert(n > 3 && feof(f));
			fclose(f);
			printf("movie %d %s ", file, argv[i]);
			for (size_t j = 0; j < n; j++) printf("%02x", data[j]);
			for (size_t cut = 0; cut <= n; cut++) emit(file, "prefix", data, cut);
			putchar('\n');
		}
		emit(file, "limits", NULL, 0);
		emit(file, "clocks", NULL, 0);
		emit(file, "seek", NULL, 0);
		emit(file, "oversize", NULL, 0);
		emit(file, "layout", NULL, 0);
		/* A negative size would be converted to SIZE_MAX for fread in C.
		 * Exercise that rejection only in the Rust replay. */
	}
	fprintf(stderr, "H2 demo: 200k clock + poll CPU: C %.3f ms\n", DemoTest_Bench() * 1000);
	return 0;
}
