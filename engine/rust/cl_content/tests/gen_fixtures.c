/* SPDX-License-Identifier: GPL-2.0-or-later
 * The only live reference in the brush tests was the dedicated BSP reader. */
#include "quakedef.h"
#include "bsp_submodels.h"
#include "submodels.h"
#include <assert.h>

int main (void)
{
	const bsp_submodel_limits_t limits = {1, 2, 2, 1};
	byte records[320];
	dmodel_t models[5];
	for (int stride = 64; stride <= 80; stride += 16)
	{
		submodel_bytes(records, 320 / stride, stride);
		assert(BSP_SubmodelStride(records, 320, &limits) == stride);
		for (int i = 0; i < 320 / stride; i++)
			BSP_ReadSubmodel(records + i * stride, stride, &models[i]);
		print_models(stride, models);
	}
	return 0;
}
