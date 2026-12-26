/* rg_device.c -- SDL_GPU backend: device, swapchain and frame (#340 P0, P1c)
 *
 * Under -gpu the window is claimed by an SDL_GPU device instead of a GL
 * context.  The GL renderer still runs, but every GL entry point it calls is
 * a counting no-op (rg_null.c); the seams the renderer draws through
 * (gl_texcreate.c, gl_texbind.c, gl_pipeline.c, gl_uniforms.c, gl_vbo.c,
 * gl_buffer.c, R_Program_Create) have SDL_GPU arms that reach the rest of the backend
 * instead (rg_internal.h has the map).  P1c draws the 2D: console, menus,
 * HUD, loading plaque.  `gpu_unrouted` reports what still reaches the null
 * table, and which routed requests the backend could not do yet.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
/* VkPhysicalDeviceFeatures: 55 VkBool32s in a fixed order since Vulkan 1.0
 * (vulkan_core.h), largePoints the 17th.  Spelled here for the reason
 * rgvkprops_t is: the build has no Vulkan headers. */
#define RGV_NUM_FEATURES	55
#define RGV_FEAT_LARGE_POINTS	16
/* The head of VkPhysicalDeviceProperties, through limits.maxImageDimension2D
 * and on to the first VkDeviceSize, which gives the limits their 8-byte
 * alignment.  Vulkan's ABI has been fixed since 1.0 (vulkan_core.h); spelled
 * here because the build has SDL_vulkan.h's handles and no Vulkan headers. */
typedef struct {
	Uint32	api_version, driver_version, vendor_id, device_id, device_type;
	char	device_name[256];	/* VK_MAX_PHYSICAL_DEVICE_NAME_SIZE */
	Uint8	cache_uuid[16];		/* VK_UUID_SIZE */
	struct {
		Uint32	max1d, max2d, max3d, maxcube, maxlayers, maxtexelbuf, maxubo, maxssbo,
			maxpush, maxalloc, maxsamplers;
		Uint64	buffer_image_granularity;
	} limits;
} rgvkprops_t;
COMPILE_TIME_ASSERT (rgvkprops_name, offsetof (rgvkprops_t, device_name) == 20);
COMPILE_TIME_ASSERT (rgvkprops_max2d, offsetof (rgvkprops_t, limits.max2d) == 300);

typedef struct {
	int		stype;		/* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 1 */
	const void	*next;
	Uint32		flags;
	const void	*app;
	Uint32		nlayers;
	const char	*const *layers;
	Uint32		nexts;
	const char	*const *exts;
} rgvkinstinfo_t;

#if defined(_WIN32) && !defined(_WIN64)
#define RG_VKAPI	__stdcall
#else
#define RG_VKAPI
#endif
typedef void *(RG_VKAPI *rgvk_gipa_t) (void *instance, const char *name);
typedef int (RG_VKAPI *rgvk_create_t) (const rgvkinstinfo_t *info, const void *alloc, void **instance);
typedef void (RG_VKAPI *rgvk_destroy_t) (void *instance, const void *alloc);
typedef int (RG_VKAPI *rgvk_enum_t) (void *instance, Uint32 *count, void **devices);
typedef void (RG_VKAPI *rgvk_props_t) (void *device, void *props);
typedef void (RG_VKAPI *rgvk_feats_t) (void *device, Uint32 *features);	/* VkPhysicalDeviceFeatures */
/* VkExtensionProperties: VK_MAX_EXTENSION_NAME_SIZE chars, then specVersion. */
typedef struct {
	char	name[256];
	Uint32	spec_version;
} rgvkextprops_t;
typedef int (RG_VKAPI *rgvk_extenum_t) (const char *layer, Uint32 *count, rgvkextprops_t *props);
#define RGV_PORTABILITY_EXT		"VK_KHR_portability_enumeration"
#define RGV_ENUMERATE_PORTABILITY	0x00000001u	/* VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR */
/* VkFormatProperties: linear-tiling, optimal-tiling and buffer features. */
typedef struct {
	Uint32	linear, optimal, buffer;
} rgvkfmtprops_t;
typedef void (RG_VKAPI *rgvk_fmtprops_t) (void *device, int format, rgvkfmtprops_t *props);
#define RGV_FILTER_LINEAR	0x00001000u	/* VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT */
#define RGV_BLEND		0x00000100u	/* VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT */
/* rg_vk_depth_linear: the device was asked.  Unasked (a driver other than
 * Vulkan, or the instance failed) is not a "no": the sampler keeps what GL
 * asked for, as before P6b, and renderer_status says it is unknown. */
#define RGV_ASKED		0x80000000u

/* The depth formats SDL_GPU has, and the VkFormat SDL 3.4.12 makes each of
 * (SDL_gpu_vulkan.c SDLToVK_TextureFormat). */
static const struct {
	SDL_GPUTextureFormat	sdl;
	int			vk;
} RGV_DEPTH_FORMATS[] = {
	{ SDL_GPU_TEXTUREFORMAT_D16_UNORM,		124 },	/* VK_FORMAT_D16_UNORM */
	{ SDL_GPU_TEXTUREFORMAT_D24_UNORM,		125 },	/* VK_FORMAT_X8_D24_UNORM_PACK32 */
	{ SDL_GPU_TEXTUREFORMAT_D32_FLOAT,		126 },	/* VK_FORMAT_D32_SFLOAT */
	{ SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT,	129 },	/* VK_FORMAT_D24_UNORM_S8_UINT */
	{ SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT,	130 },	/* VK_FORMAT_D32_SFLOAT_S8_UINT */
};

/* The float colour formats a blended render target here can have.  Vulkan
 * makes blending mandatory for R16G16B16A16_SFLOAT and optional for the
 * 32-bit ones, which MBOIT's moment targets are (#340 P6c). */
static const struct {
	SDL_GPUTextureFormat	sdl;
	int			vk;
} RGV_BLEND_FORMATS[] = {
	{ SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,	97 },	/* VK_FORMAT_R16G16B16A16_SFLOAT */
	{ SDL_GPU_TEXTUREFORMAT_R32_FLOAT,		100 },	/* VK_FORMAT_R32_SFLOAT */
	{ SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,	109 },	/* VK_FORMAT_R32G32B32A32_SFLOAT */
};
/* maxImageDimension2D of the physical device SDL_GPU named `name`, from an
 * instance of our own (no layers, no extensions, no surface); 0 when any
 * step fails or no device has that name.  SDL's Vulkan backend names the
 * device with its deviceName, so the two match.  *depth_linear gets the
 * RGV_DEPTH_FORMATS it filters linearly in optimal tiling, the tiling SDL
 * makes every texture in (#340 P6b); 0 when that cannot be asked.  *blend
 * the same for the RGV_BLEND_FORMATS it blends into (#340 P6c). */
static int RG_VulkanMax2D (const char *name, Uint32 *depth_linear, Uint32 *blend)
{
	rgvk_gipa_t	gipa;
	rgvk_create_t	create;
	rgvk_destroy_t	destroy;
	rgvk_enum_t	enumerate;
	rgvk_props_t	props;
	rgvk_fmtprops_t	fmtprops;
	rgvkinstinfo_t	info;
	void		*inst = NULL, *devs[16];
	Uint32		i, n = 16;
	int		found = 0;
	union { rgvkprops_t p; Uint8 bytes[2048]; } pr;	/* the whole struct is 824 bytes */

	if (!name || !SDL_Vulkan_LoadLibrary (NULL))
		return 0;
	gipa = (rgvk_gipa_t) SDL_Vulkan_GetVkGetInstanceProcAddr ();
	create = gipa ? (rgvk_create_t) gipa (NULL, "vkCreateInstance") : NULL;
	SDL_zero (info);
	info.stype = 1;
	if (create && create (&info, NULL, &inst) == 0 && inst)
	{
		destroy = (rgvk_destroy_t) gipa (inst, "vkDestroyInstance");
		enumerate = (rgvk_enum_t) gipa (inst, "vkEnumeratePhysicalDevices");
		props = (rgvk_props_t) gipa (inst, "vkGetPhysicalDeviceProperties");
		fmtprops = (rgvk_fmtprops_t) gipa (inst, "vkGetPhysicalDeviceFormatProperties");
		/* VK_INCOMPLETE (5) still fills the first 16 */
		if (enumerate && props && enumerate (inst, &n, devs) >= 0)
		{
			for (i = 0; i < n && i < 16 && !found; i++)
			{
				memset (&pr, 0, sizeof(pr));
				props (devs[i], &pr);
				pr.p.device_name[sizeof(pr.p.device_name) - 1] = 0;
				if (!strcmp (pr.p.device_name, name))
				{
					size_t	k;

					found = (int) pr.p.limits.max2d;
					for (k = 0; fmtprops && k < sizeof(RGV_DEPTH_FORMATS) / sizeof(RGV_DEPTH_FORMATS[0]); k++)
					{
						rgvkfmtprops_t	fp;

						memset (&fp, 0, sizeof(fp));
						fmtprops (devs[i], RGV_DEPTH_FORMATS[k].vk, &fp);
						if (fp.optimal & RGV_FILTER_LINEAR)
							*depth_linear |= 1u << k;
					}
					for (k = 0; fmtprops && k < sizeof(RGV_BLEND_FORMATS) / sizeof(RGV_BLEND_FORMATS[0]); k++)
					{
						rgvkfmtprops_t	fp;

						memset (&fp, 0, sizeof(fp));
						fmtprops (devs[i], RGV_BLEND_FORMATS[k].vk, &fp);
						if (fp.optimal & RGV_BLEND)
							*blend |= 1u << k;
					}
					if (fmtprops)
					{
						*depth_linear |= RGV_ASKED;
						*blend |= RGV_ASKED;
					}
				}
			}
		}
		if (destroy)
			destroy (inst, NULL);
	}
	SDL_Vulkan_UnloadLibrary ();
	return found;
}

/* 1 when every Vulkan physical device has largePoints, 0 when one lacks it,
 * -1 when it could not be asked (no loader, no instance, no device, or more
 * than 16 devices).  Only 1 makes RG_TryDevice ask SDL for the feature. */
static int RG_VulkanLargePointsAll (void)
{
	rgvk_gipa_t	gipa;
	rgvk_create_t	create;
	rgvk_destroy_t	destroy;
	rgvk_enum_t	enumerate;
	rgvk_feats_t	feats;
	rgvkinstinfo_t	info;
	void		*inst = NULL, *devs[16];
	Uint32		i, n = 16;
	int		all = -1;

	rgvk_extenum_t	extenum;
	static const char *const portability[1] = { RGV_PORTABILITY_EXT };

	if (!SDL_Vulkan_LoadLibrary (NULL))
		return -1;
	gipa = (rgvk_gipa_t) SDL_Vulkan_GetVkGetInstanceProcAddr ();
	create = gipa ? (rgvk_create_t) gipa (NULL, "vkCreateInstance") : NULL;
	extenum = gipa ? (rgvk_extenum_t) gipa (NULL, "vkEnumerateInstanceExtensionProperties") : NULL;
	SDL_zero (info);
	info.stype = 1;
	/* See the devices SDL sees: SDL enables portability enumeration
	 * whenever the loader offers it (VULKAN_INTERNAL_CreateInstance), and
	 * without it a portability-only driver is hidden from this instance. */
	if (extenum)
	{
		Uint32		ne = 0, k;
		rgvkextprops_t	*ep;

		if (extenum (NULL, &ne, NULL) == 0 && ne > 0 &&
		    (ep = (rgvkextprops_t *) SDL_calloc (ne, sizeof(*ep))) != NULL)
		{
			if (extenum (NULL, &ne, ep) >= 0)
			{
				for (k = 0; k < ne; k++)
				{
					ep[k].name[sizeof(ep[k].name) - 1] = 0;
					if (!strcmp (ep[k].name, RGV_PORTABILITY_EXT))
					{
						info.flags = RGV_ENUMERATE_PORTABILITY;
						info.nexts = 1;
						info.exts = portability;
					}
				}
			}
			SDL_free (ep);
		}
	}
	if (create && create (&info, NULL, &inst) == 0 && inst)
	{
		destroy = (rgvk_destroy_t) gipa (inst, "vkDestroyInstance");
		enumerate = (rgvk_enum_t) gipa (inst, "vkEnumeratePhysicalDevices");
		feats = (rgvk_feats_t) gipa (inst, "vkGetPhysicalDeviceFeatures");
		/* VK_SUCCESS only: VK_INCOMPLETE means a device went unseen */
		if (enumerate && feats && enumerate (inst, &n, devs) == 0 && n > 0 && n <= 16)
		{
			all = 1;
			for (i = 0; i < n; i++)
			{
				Uint32	f[RGV_NUM_FEATURES];

				SDL_zeroa (f);
				feats (devs[i], f);
				if (!f[RGV_FEAT_LARGE_POINTS])
					all = 0;
			}
		}
		if (destroy)
			destroy (inst, NULL);
	}
	SDL_Vulkan_UnloadLibrary ();
	return all;
}
