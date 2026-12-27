/* SPDX-License-Identifier: GPL-2.0-or-later */
static void submodel_bytes (byte *records, int count, int stride)
{
	dmodel_t model = {.mins = {-2, -3, -1}, .maxs = {1, 1, 0}, .origin = {11, 12, 13},
		.headnode = {0, 0, -1, -2, -1, -2}, .visleafs = 1, .numfaces = 1};
	for (int i = 0; i < count; i++)
	{
		model.headnode[0] = i % 2;
		memcpy(records + i * stride, &model, stride - 12);
		memcpy(records + (i + 1) * stride - 12, &model.visleafs, 12);
	}
}

static void print_models (int stride, const dmodel_t *models)
{
	for (int i = 0; i < 320 / stride; i++)
	{
		printf("%d %d ", stride, i);
		for (size_t j = 0; j < sizeof(*models); j++)
			printf("%02x", ((const byte *)&models[i])[j]);
		putchar('\n');
	}
}
