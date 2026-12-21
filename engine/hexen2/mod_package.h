/* Loose metadata for the Mods menu. Include after quakedef.h. */
#ifndef HX2_MOD_PACKAGE_H
#define HX2_MOD_PACKAGE_H

#include <errno.h>
#if defined(PLATFORM_UNIX)
#include <sys/stat.h>
#endif

typedef enum
{
	MOD_DEP_OPTIONAL,
	MOD_DEP_REQUIRED,
	MOD_DEP_FORBIDDEN,
	MOD_DEP_INVALID
} mod_dependency_t;

/* Exactly one declaration; a present but empty or ambiguous file must not
 * silently relax the dependency. Never send metadata to the command parser. */
static mod_dependency_t M_ParseModPackage (char *text)
{
	mod_dependency_t dep = MOD_DEP_INVALID;
	char *line, *end, *value;

	while (*text)
	{
		line = text + strspn(text, " \t");
		end = line + strcspn(line, "\r\n");
		text = end + strspn(end, "\r\n");
		if (line == end || *line == '#' || *line == ';')
			continue;
		while (end > line && (end[-1] == ' ' || end[-1] == '\t'))
			end--;
		*end = '\0';

		if (dep != MOD_DEP_INVALID || strncmp(line, "portals", 7) ||
		    (line[7] != ' ' && line[7] != '\t'))
			return MOD_DEP_INVALID;
		value = line + 7 + strspn(line + 7, " \t");
		if (!strcmp(value, "required"))
			dep = MOD_DEP_REQUIRED;
		else if (!strcmp(value, "optional"))
			dep = MOD_DEP_OPTIONAL;
		else if (!strcmp(value, "forbidden"))
			dep = MOD_DEP_FORBIDDEN;
		else
			return MOD_DEP_INVALID;
	}
	return dep;
}

/* Match the game's mount order. Only absence permits falling through to the
 * other root, or to legacy mods' free choice of playing with Portals. */
static mod_dependency_t M_ModDependency (const char *basedir, const char *userbase,
					const char *dir)
{
	const char *roots[] = { userbase, basedir };
	char path[MAX_OSPATH], text[1025];
	size_t i, n;
	FILE *f;
#if defined(PLATFORM_UNIX)
	struct stat st;
#endif

	for (i = 0; i < 2; i++)
	{
		if (!roots[i] || !*roots[i] || (i == 0 && !strcmp(userbase, basedir)))
			continue;
		if (q_snprintf(path, sizeof(path), "%s/%s/hexenwail.package", roots[i], dir) >= (int)sizeof(path))
			return MOD_DEP_INVALID;
#if defined(PLATFORM_UNIX)
		/* Do not block the menu opening a FIFO or follow a metadata symlink. */
		if (lstat(path, &st) != 0)
		{
			if (errno == ENOENT)
				continue;
			return MOD_DEP_INVALID;
		}
		if (!S_ISREG(st.st_mode))
			return MOD_DEP_INVALID;
#endif
		f = Sys_fopen(path, "rb");
		if (!f)
		{
			if (errno == ENOENT)
				continue;
			return MOD_DEP_INVALID;
		}
		/* Read one extra byte so a valid prefix cannot hide a longer file. */
		n = fread(text, 1, sizeof(text), f);
		if (ferror(f))
			n = sizeof(text);
		if (fclose(f) || n == sizeof(text) || memchr(text, '\0', n))
			return MOD_DEP_INVALID;
		text[n] = '\0';
		return M_ParseModPackage(text);
	}
	return MOD_DEP_OPTIONAL;
}

#endif /* HX2_MOD_PACKAGE_H */
