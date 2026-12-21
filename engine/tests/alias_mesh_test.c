/* Exercise the actual MDL command builder. Link with --gc-sections so no GL
 * context or engine stubs are needed. */
#include <assert.h>
#include "../h2shared/gl_mesh.c"

static aliashdr_t header;
aliashdr_t *pheader = &header;
stvert_t stverts[MAXALIASVERTS];
mtriangle_t triangles[MAXALIASTRIS];

static int cmd, vert;

static void build (const mtriangle_t *tris, int count)
{
	int i;
	pheader->numtris = count;
	pheader->numverts = 6;
	pheader->skinwidth = pheader->skinheight = 64;
	for (i = 0; i < 12; i++)
	{
		stverts[i].s = i;
		stverts[i].t = 2*i;
		stverts[i].onseam = (i & 1) ? ALIAS_ONSEAM : 0;
	}
	memcpy (triangles, tris, count * sizeof(*tris));
	BuildTris ();
	cmd = vert = 0;
}

static void expect_run (int count, const int *v, const int *st, int back)
{
	int i;
	assert (commands[cmd++] == count);
	for (i = 0; i < abs(count); i++)
	{
		float s = (st[i] + 0.5f) / 64;
		float t = (2*st[i] + 0.5f) / 64;
		if (back && (st[i] & 1))
			s += 0.5f;
		assert (vertexorder[vert++] == v[i]);
		assert (!memcmp (&commands[cmd++], &s, sizeof(s)));
		assert (!memcmp (&commands[cmd++], &t, sizeof(t)));
	}
}

static void expect_end (void)
{
	assert (commands[cmd] == 0 && cmd + 1 == numcommands);
	assert (vert == numorder);
}

int main (void)
{
	/* A strip may jump backwards in file order (but never before its
	 * seed). Reject both a different face and a split texture edge. */
	static const mtriangle_t strip[] = {
		{0,  {0,1,2}, {0,1,2}},
		{16, {2,1,3}, {2,1,3}},
		{0,  {2,1,3}, {2,7,3}},
		{0,  {2,3,4}, {2,3,4}},
		{0,  {3,2,1}, {3,2,1}},
		{0,  {4,3,5}, {4,3,5}}
	};
	/* The legacy fan starts on vertices 0,2 but ST indices 8,7. */
	static const mtriangle_t fan[] = {
		{0, {0,1,2}, {6,7,8}},
		{0, {0,2,3}, {8,7,9}},
		{0, {0,3,4}, {8,9,10}}
	};
	/* The first two seeds both match both later triangles. The second
	 * seed must stop at the already consumed first match, not skip it. */
	static const mtriangle_t shared[] = {
		{16, {0,1,2}, {0,1,2}},
		{16, {3,1,2}, {3,1,2}},
		{16, {2,1,4}, {2,1,4}},
		{16, {2,1,5}, {2,1,5}}
	};
	static const int order[] = {0,1,2,3,4,5};

	build (strip, 6);
	expect_run (6, order, order, 1);
	expect_run (-3, (int[]){2,1,3}, (int[]){2,1,3}, 0);
	expect_run (-3, (int[]){2,1,3}, (int[]){2,7,3}, 1);
	expect_end ();

	build (fan, 3);
	expect_run (-5, order, (int[]){6,7,8,9,10}, 1);
	expect_end ();

	build (shared, 4);
	expect_run (4, (int[]){0,1,2,4}, (int[]){0,1,2,4}, 0);
	expect_run (-3, (int[]){3,1,2}, (int[]){3,1,2}, 0);
	expect_run (-3, (int[]){2,1,5}, (int[]){2,1,5}, 0);
	expect_end ();
	return 0;
}
