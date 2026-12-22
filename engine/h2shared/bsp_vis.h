/* BSP visibility rows for the GL, software and dedicated model loaders. */
#ifndef BSP_VIS_H
#define BSP_VIS_H

/* A server tick often visits several leaves around the same player.
 * Keep the keys together so lookup need not touch any cold row data.
 * Compressed rows are immutable until the hunk is reused on a map load. */
#define VIS_CACHE_ROWS 8
static struct {
	const byte *source;
	int bytes;
} vis_keys[VIS_CACHE_ROWS];
static unsigned int vis_next;

static void Mod_ClearVisCache (void)
{
	memset (vis_keys, 0, sizeof(vis_keys));
	vis_next = 0;
}

static void Mod_ExpandVis (const byte *in, byte *decompressed, int row)
{
	int pos = 0;

	if (!in)
	{
		memset (decompressed, 0xff, row);
		return;
	}

	/* Clear once instead of filling each zero run separately. Keep the
	 * cursor as an integer: an oversized final run can skip past the row
	 * without forming an out-of-bounds pointer. compressed_vis provides
	 * no input end, so this only bounds the output. */
	memset (decompressed, 0, row);
	while (pos < row)
	{
		byte literal = *in++;
		if (literal)
			decompressed[pos++] = literal;
		else
			pos += *in++;
	}
}

static byte *Mod_DecompressVis (const byte *in, const qmodel_t *model)
{
	/* SV_FatPVS consumes (numleafs + 31) >> 3 bytes, three beyond
	 * the logical row. Leave room even for a maximum-size BSP. */
	static byte rows[VIS_CACHE_ROWS][(MAX_MAP_LEAFS + 31) / 8];
	int numleafs = model->numleafs;
	int row, i;

	if (numleafs < 0)
		numleafs = 0;
	else if (numleafs > MAX_MAP_LEAFS)
		numleafs = MAX_MAP_LEAFS;
	row = (numleafs + 7) >> 3;
	if (!row)
		return rows[0];

	for (i = 0; i < VIS_CACHE_ROWS; i++)
		if (vis_keys[i].bytes == row && vis_keys[i].source == in)
			return rows[i];

	i = vis_next++ % VIS_CACHE_ROWS;
	Mod_ExpandVis (in, rows[i], row);
	memset (rows[i] + row, 0, 3);
	vis_keys[i].source = in;
	vis_keys[i].bytes = row;
	return rows[i];
}

#endif
