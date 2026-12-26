/* SPDX-License-Identifier: GPL-2.0-or-later
 * Only the C owner of a completed, cancelled operation may deliver it.
 * Keep host globals separate from the harness's synthetic engine storage. */
#ifndef VM_DISPOSITION_H
#define VM_DISPOSITION_H
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void VM_CheckDisposition(const char *reason)
{
	const char *paths = getenv("VM_HOST_CHECK");
	if (!paths || !*paths || !reason || !*reason) abort();
	while (paths) {
		const char *next = strchr(paths, '\n');
		size_t len = next ? (size_t)(next - paths) : strlen(paths);
		char path[4096];
		if (len >= sizeof(path)) abort();
		memcpy(path, paths, len);
		path[len] = 0;
		void *host = dlopen(path, RTLD_NOW | RTLD_LOCAL);
		void (*deliver)(const char *) = host ? dlsym(host, "CheckHostDisposition") : NULL;
		if (!deliver) {
			fprintf(stderr, "cannot load VM host: %s\n", dlerror());
			abort();
		}
		deliver(reason);
		dlclose(host);
		paths = next ? next + 1 : NULL;
	}
}
#endif
