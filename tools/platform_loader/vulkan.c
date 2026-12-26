/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compare loader calls, instance flags, physical device queries, output bits
 * and cleanup ordering. No SDL or Vulkan runtime is linked. */
#include "quakedef.h"
#include "sdl_inc.h"
#include <SDL3/SDL_vulkan.h>
#include <stddef.h>

#define RG_VulkanMax2D Reference_Max2D
#define RG_VulkanLargePointsAll Reference_LargePointsAll
#include "original_vk.inc"
#undef RG_VulkanMax2D
#undef RG_VulkanLargePointsAll
int RG_VulkanMax2D (const char *name, Uint32 *depth, Uint32 *blend);
int RG_VulkanLargePointsAll (void);

static const char *problem;
static int instance, devices[16];
#define CASE(s) (!strcmp(problem, s))
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s failed at %d: %s\n", problem, __LINE__, #expr); exit(1); } } while (0)

bool SDLCALL SDL_Vulkan_LoadLibrary (const char *path)
{
	CHECK (!path);
	puts ("load");
	return !CASE("load");
}

void SDLCALL SDL_Vulkan_UnloadLibrary (void)
{
	puts ("unload");
}

#ifndef SDL_memset
void *SDLCALL SDL_memset (void *p, int value, size_t size)
{
	return memset (p, value, size);
}
#endif

void *SDLCALL SDL_calloc (size_t n, size_t size)
{
	printf ("allocate:%zu:%zu\n", n, size);
	return CASE("oom") ? NULL : calloc (n, size);
}

void SDLCALL SDL_free (void *p)
{
	puts ("free");
	free (p);
}

static int RG_VKAPI Extensions (const char *layer, Uint32 *n, rgvkextprops_t *ep)
{
	CHECK (!layer);
	printf ("extensions:%d:%u\n", !!ep, *n);
	if (!ep)
	{
		*n = CASE("empty-extensions") ? 0 : 2;
		return CASE("count-error") ? -1 : 0;
	}
	CHECK (*n == 2);
	memset (ep[0].name, 'X', sizeof(ep[0].name));
	strcpy (ep[1].name, CASE("no-portability") ? "other" : RGV_PORTABILITY_EXT);
	return CASE("extension-error") ? -1 : CASE("extension-incomplete") ? 5 : 0;
}

static int RG_VKAPI Create (const rgvkinstinfo_t *info, const void *alloc, void **inst)
{
	CHECK (!alloc && !*inst && info->stype == 1 && !info->next && !info->app);
	CHECK (!info->nlayers && !info->layers && info->nexts <= 1);
	CHECK (!!info->exts == !!info->nexts);
	printf ("create:%u:%u:%s\n", info->flags, info->nexts, info->nexts ? info->exts[0] : "-");
	*inst = CASE("null-instance") ? NULL : &instance;
	return CASE("create-error") ? -1 : 0;
}

static void RG_VKAPI Destroy (void *inst, const void *alloc)
{
	CHECK (inst == &instance && !alloc);
	puts ("destroy");
}

static int RG_VKAPI Enumerate (void *inst, Uint32 *n, void **dev)
{
	CHECK (inst == &instance && *n == 16);
	puts ("enumerate");
	for (int i = 0; i < 16; ++i)
		dev[i] = &devices[i];
	*n = CASE("empty") ? 0 : CASE("overflow") ? 17 : CASE("sixteen") || CASE("incomplete") ? 16 : 3;
	return CASE("enum-error") ? -1 : CASE("incomplete") ? 5 : 0;
}

static void RG_VKAPI Features (void *dev, Uint32 *f)
{
	int i = (int *)dev - devices;
	printf ("features:%d\n", i);
	for (int k = 0; k < RGV_NUM_FEATURES; ++k)
	{
		CHECK (!f[k]);
		f[k] = 1;
	}
	if (CASE("no-large") && i == 1)
		f[RGV_FEAT_LARGE_POINTS] = 0;
}

static void RG_VKAPI Properties (void *dev, void *raw)
{
	int i = (int *)dev - devices;
	rgvkprops_t *p = raw;
	printf ("properties:%d\n", i);
	memset (raw, 0, 824);
	if (i == 1 && !CASE("absent") && !CASE("sixteen"))
		strcpy (p->device_name, "chosen");
	else if (i == 15 || (i == 2 && CASE("zero-limit")))
		strcpy (p->device_name, "chosen");
	else
		memset (p->device_name, 'x', sizeof(p->device_name));
	p->limits.max2d = CASE("zero-limit") && i == 1 ? 0 : 4096u + i;
}

static void RG_VKAPI FormatProperties (void *dev, int format, rgvkfmtprops_t *p)
{
	printf ("format:%td:%d\n", (int *)dev - devices, format);
	CHECK (!p->optimal && !p->linear && !p->buffer);
	p->linear = p->buffer = ~0u;
	if (!CASE("no-formats"))
		p->optimal = (format & 1) ? RGV_FILTER_LINEAR : RGV_BLEND;
}

static void *RG_VKAPI Lookup (void *inst, const char *name)
{
	CHECK (!inst || inst == &instance);
	printf ("lookup:%d:%s\n", !!inst, name);
	if (CASE(name)) return NULL;
	if (!strcmp (name, "vkCreateInstance")) return Create;
	if (!strcmp (name, "vkEnumerateInstanceExtensionProperties")) return Extensions;
	if (!strcmp (name, "vkDestroyInstance")) return Destroy;
	if (!strcmp (name, "vkEnumeratePhysicalDevices")) return Enumerate;
	if (!strcmp (name, "vkGetPhysicalDeviceProperties")) return Properties;
	if (!strcmp (name, "vkGetPhysicalDeviceFormatProperties")) return FormatProperties;
	if (!strcmp (name, "vkGetPhysicalDeviceFeatures")) return Features;
	CHECK (0);
}

SDL_FunctionPointer SDLCALL SDL_Vulkan_GetVkGetInstanceProcAddr (void)
{
	puts ("get-proc");
	return CASE("no-lookup") ? NULL : (SDL_FunctionPointer)Lookup;
}

int main (int argc, char **argv)
{
	const char *const cases[] = {
		"success", "load", "no-lookup", "vkCreateInstance", "create-error", "null-instance",
		"vkEnumerateInstanceExtensionProperties", "oom", "empty-extensions", "count-error",
		"extension-error", "extension-incomplete", "no-portability", "vkDestroyInstance",
		"vkEnumeratePhysicalDevices", "vkGetPhysicalDeviceProperties", "vkGetPhysicalDeviceFormatProperties",
		"vkGetPhysicalDeviceFeatures", "enum-error", "empty", "sixteen", "overflow", "incomplete",
		"no-large", "absent", "zero-limit", "no-formats", "null-name"
	};
	int reference = argc == 2 && !strcmp (argv[1], "reference");
	for (size_t i = 0; i < SDL_arraysize(cases); i++)
	{
		Uint32 depth = 0x40, blend = 0x80;
		problem = cases[i];
		puts (problem);
		const char *name = CASE("null-name") ? NULL : "chosen";
		int result = reference ? Reference_Max2D (name, &depth, &blend) : RG_VulkanMax2D (name, &depth, &blend);
		printf ("max:%d,depth:%x,blend:%x\n", result, depth, blend);
		result = reference ? Reference_LargePointsAll () : RG_VulkanLargePointsAll ();
		printf ("large:%d\n", result);
	}
	return 0;
}
