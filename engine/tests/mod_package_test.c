/* Exercise the Mods menu reader with real, isolated install and user roots. */
#include "quakedef.h"
#include "mod_package.h"
#include <sys/stat.h>
#include <unistd.h>

#define BASE_FILE "base/mod/hexenwail.package"
#define USER_FILE "user/mod/hexenwail.package"

static int failures;

#define REQUIRE(ok) do { if (!(ok)) { perror(#ok); exit(1); } } while (0)
#define EXPECT(root, expected) do { \
	mod_dependency_t got = M_ModDependency("base", root, "mod"); \
	if (got != (expected)) { \
		fprintf(stderr, "mod_package:%d: expected %s, got %d\n", __LINE__, #expected, (int)got); \
		failures++; \
	} \
} while (0)

static void put_file (const char *path, const char *data, size_t bytes)
{
	FILE *f = Sys_fopen(path, "wb");
	REQUIRE(f != NULL);
	REQUIRE(fwrite(data, 1, bytes, f) == bytes);
	REQUIRE(fclose(f) == 0);
}

#define PUT(path, literal) put_file(path, literal, sizeof(literal) - 1)

int main (void)
{
	char tmp[] = "/tmp/mod-package-XXXXXX";
	char large[1025] = "portals forbidden\n#";
	char longroot[MAX_OSPATH + 1];

	REQUIRE(mkdtemp(tmp) != NULL);
	REQUIRE(chdir(tmp) == 0);
	REQUIRE(mkdir("base", 0700) == 0);
	REQUIRE(mkdir("base/mod", 0700) == 0);
	EXPECT("user", MOD_DEP_OPTIONAL);
	PUT(BASE_FILE, "\t# expansion\r\n\r\n ; comment\n  portals\t required \t\r\n");
	EXPECT(NULL, MOD_DEP_REQUIRED);
	EXPECT("", MOD_DEP_REQUIRED);
	EXPECT("base", MOD_DEP_REQUIRED);
	REQUIRE(mkdir("user", 0700) == 0);
	REQUIRE(mkdir("user/mod", 0700) == 0);
	EXPECT("user", MOD_DEP_REQUIRED);
	PUT(USER_FILE, "portals forbidden");
	EXPECT("user", MOD_DEP_FORBIDDEN);
	PUT(USER_FILE, "portals optional\n");
	EXPECT("user", MOD_DEP_OPTIONAL);

	/* Bad user metadata must not fall back to the valid base declaration. */
	PUT(USER_FILE, "");
	EXPECT("user", MOD_DEP_INVALID);
	PUT(USER_FILE, "# portals required\n");
	EXPECT("user", MOD_DEP_INVALID);
	PUT(USER_FILE, "portals require\n");
	EXPECT("user", MOD_DEP_INVALID);
	PUT(USER_FILE, "portalsrequired");
	EXPECT("user", MOD_DEP_INVALID);
	PUT(USER_FILE, "portals required\nportals forbidden\n");
	EXPECT("user", MOD_DEP_INVALID);
	PUT(USER_FILE, "portals optional\nexec custom.cfg\n");
	EXPECT("user", MOD_DEP_INVALID);
	PUT(USER_FILE, "portals optional; quit");
	EXPECT("user", MOD_DEP_INVALID);
	PUT(USER_FILE, "portals optional\0hidden");
	EXPECT("user", MOD_DEP_INVALID);
	memset(large + strlen(large), 'x', sizeof(large) - strlen(large));
	put_file(USER_FILE, large, sizeof(large) - 1);
	EXPECT("user", MOD_DEP_FORBIDDEN);
	put_file(USER_FILE, large, sizeof(large));
	EXPECT("user", MOD_DEP_INVALID);
	memset(longroot, 'x', sizeof(longroot) - 1);
	longroot[sizeof(longroot) - 1] = '\0';
	EXPECT(longroot, MOD_DEP_INVALID);
	REQUIRE(unlink(USER_FILE) == 0);
	REQUIRE(mkdir(USER_FILE, 0700) == 0);
	EXPECT("user", MOD_DEP_INVALID);
	REQUIRE(rmdir(USER_FILE) == 0);
	EXPECT("user", MOD_DEP_REQUIRED);

	REQUIRE(unlink(BASE_FILE) == 0);
	REQUIRE(rmdir("base/mod") == 0);
	REQUIRE(rmdir("base") == 0);
	REQUIRE(rmdir("user/mod") == 0);
	REQUIRE(rmdir("user") == 0);
	REQUIRE(chdir("/") == 0);
	REQUIRE(rmdir(tmp) == 0);
	return failures != 0;
}
