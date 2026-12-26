/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Freeze each session with pristine engine globals but a shared userdir.
 */
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

extern void qf_setup(void);
extern size_t qf_case_count(void);
extern const char *qf_run(size_t index);

int main(void)
{
	size_t i;
	qf_setup();
	for (i = 0; i < qf_case_count(); i++) {
		int status;
		pid_t pid = fork();
		if (pid == 0) {
			const char *record = qf_run(i);
			_exit(!record || puts(record) < 0 || fflush(stdout));
		}
		if (pid < 0 || waitpid(pid, &status, 0) != pid ||
		    !WIFEXITED(status) || WEXITSTATUS(status)) {
			fprintf(stderr, "failed to freeze case %zu\n", i);
			return 1;
		}
	}
	return 0;
}
