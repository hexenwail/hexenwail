/* BSP visibility rows for the GL, software and dedicated model loaders. */
#ifndef BSP_VIS_H
#define BSP_VIS_H

static byte *Mod_DecompressVis (const byte *in, const qmodel_t *model)
{
	static byte decompressed[(MAX_MAP_LEAFS + 7) / 8];
	int numleafs = model->numleafs;
	int row, pos = 0;

	if (numleafs < 0)
		numleafs = 0;
	else if (numleafs > MAX_MAP_LEAFS)
		numleafs = MAX_MAP_LEAFS;
	row = (numleafs + 7) >> 3;
	if (!in)
	{
		memset (decompressed, 0xff, row);
		return decompressed;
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
	return decompressed;
}

#endif
