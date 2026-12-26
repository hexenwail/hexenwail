/* SPDX-License-Identifier: GPL-2.0-or-later */
typedef struct {
	void (*save)(void), (*load)(void), (*remove)(void);
	int (*save_gip)(qboolean);
	int (*load_gip)(const char *, const char *, int);
	void (*restore)(int);
	void (*erase)(const char *);
#ifndef SERVERONLY
	qboolean (*named)(const char *, qboolean);
#endif
} save_api_t;
extern const save_api_t reference, port;
