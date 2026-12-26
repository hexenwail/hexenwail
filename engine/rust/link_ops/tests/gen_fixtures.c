// SPDX-License-Identifier: GPL-2.0-or-later
// Freeze the caller-visible state after every operation in the link_ops harness.
#include "q_stdinc.h"
#include "link_ops.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

enum { HEAD = 8, CANARY = 0x5a5a5a5a };
static const char ids[] = "01234567H";
typedef struct {
	int id;
	unsigned before;
	link_t link;
	unsigned after;
} node_t;
static node_t nodes[HEAD + 1];
static link_t poison;

static char name_of(const link_t *link)
{
	if (link == &poison)
		return '.';
	for (int i = 0; i <= HEAD; ++i)
		if (link == &nodes[i].link)
			return ids[i];
	abort();
}

// As in world.c, recover the enclosing object and read its payload. Keep the
// prefix even for cycles that never return to the sentinel.
static void walk(int backwards)
{
	link_t *head = &nodes[HEAD].link;
	link_t *p = backwards ? head->prev : head->next;
	if (p == head)
		putchar('-');
	for (int n = 0; p != head; ++n) {
		if (n > HEAD) {
			putchar('!');
			break;
		}
		if (p == &poison)
			abort();
		putchar(ids[STRUCT_FROM_LINK(p, node_t, link)->id]);
		p = backwards ? p->prev : p->next;
	}
}

static void state(const char *op, int node, int anchor)
{
	printf("%s %c %c ", op, ids[node], anchor < 0 ? '-' : ids[anchor]);
	for (int i = 0; i <= HEAD; ++i) {
		const node_t *p = &nodes[i];
		if (p->id != i || p->before != CANARY || p->after != CANARY)
			abort();
		putchar(name_of(p->link.prev));
		putchar(name_of(p->link.next));
	}
	putchar(' ');
	walk(0);
	putchar(' ');
	walk(1);
	putchar('\n');
}

static void clear(int i)
{
	ClearLink(&nodes[i].link);
	state("clear", i, -1);
}

static void unlink_node(int i)
{
	RemoveLink(&nodes[i].link);
	state("remove", i, -1);
}

static void before(int i, int anchor)
{
	InsertLinkBefore(&nodes[i].link, &nodes[anchor].link);
	state("before", i, anchor);
}

static void after(int i, int anchor)
{
	InsertLinkAfter(&nodes[i].link, &nodes[anchor].link);
	state("after", i, anchor);
}

static void start(const char *scenario, int count)
{
	printf("reset %s\n", scenario);
	for (int i = 0; i <= HEAD; ++i)
		nodes[i] = (node_t){ i, CANARY, { &poison, &poison }, CANARY };
	clear(HEAD);
	for (int i = 0; i < count; ++i)
		before(i, HEAD);
}

int main(void)
{
	// Record exact multiples of pointer size/alignment, independent of word size.
	const size_t size = sizeof(void *), align = _Alignof(void *);
	if (sizeof(link_t) != 2 * size || _Alignof(link_t) != align ||
	    offsetof(link_t, prev) != 0 || offsetof(link_t, next) != size)
		abort();
	printf("layout %zu %zu %zu %zu\n", sizeof(link_t) / size, _Alignof(link_t) / align,
	       offsetof(link_t, prev) / size, offsetof(link_t, next) / size);

	start("empty", 0);
	unlink_node(HEAD);
	unlink_node(HEAD);
	for (int i = 0; i < HEAD; ++i)
		clear(i);
	unlink_node(3);

	start("single", 1);
	unlink_node(0);
	before(0, HEAD);

	start("prepend", 0);
	for (int i = 0; i < HEAD; ++i)
		after(i, HEAD);

	start("middle", 4);
	before(4, 2);
	unlink_node(4);
	after(4, 1);
	unlink_node(4);
	before(4, 3);

	start("append-and-relink", HEAD);
	unlink_node(3);
	before(3, 6);
	unlink_node(0);
	unlink_node(7);
	after(0, HEAD);
	before(7, HEAD);
	unlink_node(5);
	unlink_node(5);

	start("duplicate", 1);
	before(0, HEAD);
	unlink_node(0);

	start("absent", 3);
	clear(5);
	unlink_node(5);

	start("self", 0);
	clear(0);
	clear(1);
	before(0, 0);
	after(1, 1);

	start("already-before", 3);
	before(1, 2);
	start("already-after", 3);
	after(2, 1);

	// Self-insertion with distinct live neighbours makes write order observable.
	start("live-self-before", 3);
	before(1, 1);
	start("live-self-after", 3);
	after(1, 1);
	return 0;
}
