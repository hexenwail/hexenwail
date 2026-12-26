// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the utility ABI as consumed by HCC/DHCC and the entity readers.
#include "q_stdinc.h"
#include "compiler.h"
#include "cmdlib.h"
#include <assert.h>
#include <sys/time.h>

static void tokens(const char *input)
{
	const char *end = input + strlen(input), *cursor = input, *next;
	while ((next = COM_Parse(cursor)) != NULL) {
		assert(next > cursor && next <= end);
		printf("%td:", next - input);
		for (const unsigned char *p = (unsigned char *)com_token; *p; ++p)
			printf("%02x", *p);
		putchar('\n');
		cursor = next;
	}
	assert(com_token[0] == 0);
	puts("end");
}

static void words(size_t n, int quoted)
{
	char word[sizeof(com_token) + 3];
	memset(word, 'x', n + 2);
	if (quoted)
		word[0] = word[n + 1] = '"';
	word[n + 2 * quoted] = 0;
	tokens(word);
}

static double now(void)
{
	struct timeval tv;
	assert(gettimeofday(&tv, NULL) == 0);
	return tv.tv_sec + tv.tv_usec / 1000000.0;
}

int main(int argc, char **argv)
{
	char buf[8];
	if (argc > 1) {
		if (!strcmp(argv[1], "hex")) ParseNum("$12Qf");
		if (!strcmp(argv[1], "copy")) qerr_strlcpy("foo", 45, buf, "12345678", sizeof(buf));
		if (!strcmp(argv[1], "append")) {
			strcpy(buf, "12");
			qerr_strlcat("bar", 27, buf, "345678", sizeof(buf));
		}
		if (!strcmp(argv[1], "alloc")) SafeMalloc(SIZE_MAX);
		if (!strcmp(argv[1], "long")) words(sizeof(com_token), 0);
		if (!strcmp(argv[1], "quoted")) words(sizeof(com_token), 1);
		return 2;  // The operation should have exited via COM_Error.
	}

	char *args[] = {"-ignored", "-SRC", "maps", "-src", "-Debug"};
	myargv = args;
	myargc = sizeof(args) / sizeof(*args);
	printf("args %d %d %d %d\n", CheckParm("-ignored"), CheckParm("-src"),
	       CheckParm("-DEBUG"), CheckParm("-mis"));

	com_token[0] = '!';
	assert(COM_Parse(NULL) == NULL && !com_token[0]);
	tokens("");
	tokens("\r\n // skip\n/* also */  /**/\tprogs.dat\n\"a b.hc\" // tail");
	tokens("{key:'value'(a:b)} \"\"\"//literal /*x*/\n{}\"end");
	tokens("a//b c/**/d mid\"quote / /*unterminated*");
	tokens("\377high\200byte \"\300\376\" \"unterminated");
	words(sizeof(com_token) - 1, 0);
	words(sizeof(com_token) - 1, 1);

	for (int i = 1; i <= 255; ++i) {
		char s[] = {(char)i, 0};
		int delta = q_strcasecmp(s, "a");
		assert(q_strlwr(s) == s);
		unsigned char lower = s[0];
		assert(q_strupr(s) == s);
		printf("case %d %u %u\n", delta, lower, (unsigned char)s[0]);
	}
	char prefix[] = {'a', 'B'};  // A bounded comparison needs no trailing NUL.
	printf("ncmp %d %d %d\n", q_strncasecmp(NULL, prefix, 0),
	       q_strncasecmp(prefix, "AbZ", 2), q_strncasecmp("abc", "aB", 3));

	const char *numbers[] = {"", "0", "$", "$ABCdef", "0x", "0x80000000",
	                         "0X12", " -42xyz", "007", " +25", "$123456789"};
	for (size_t i = 0; i < sizeof(numbers) / sizeof(*numbers); ++i)
		printf("num %d\n", ParseNum(numbers[i]));
	printf("hex %d\n", ParseHex("fFFFFFFF"));

	size_t len = qerr_strlcpy("copy", 1, buf, "Abc", sizeof(buf));
	size_t total = qerr_strlcat("cat", 2, buf, " deF", sizeof(buf));
	char *copy = SafeStrdup(buf);
	buf[0] = '!';
	printf("copy %zu %zu %s\n", len, total, copy);
	free(copy);
	unsigned char *block = SafeMalloc(257);
	for (int i = 0; i < 257; ++i)
		assert(block[i] == 0);
	free(block);

	double before = now();
	double stamp = COM_GetTime();
	double after = now();
	assert(stamp >= before && stamp <= after);
	return 0;
}
