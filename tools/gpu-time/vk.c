/* SDL_VULKAN_LIBRARY proxy for Hexenwail's single SDL_GPU Vulkan device.
 * SDL 3.4 uses one unified queue, primary one-shot command buffers and
 * vkResetCommandBuffer after fence retirement (also on cancellation).
 * No SDL private structures or changes to submission/synchronization. */
#include "trace.h"
#include <vulkan/vulkan_core.h>

enum { BUFFERS = 16, PASSES = 128 };
static VkDevice device;
static VkQueryPool pool;
static uint64_t mask;
static double period;

struct pass {
	const char *label;
	unsigned x, y, z;
	stamp cpu;
};

static struct batch {
	VkCommandBuffer cmd;
	unsigned id, count;
	int frame;
	bool submitted;
	struct pass passes[PASSES];
} slots[BUFFERS];

static struct batch *find(VkCommandBuffer cmd)
{
	for (int i = 0; i < BUFFERS; i++)
		if (slots[i].cmd == cmd)
			return slots + i;
	return NULL;
}

static unsigned first(const struct batch *b)
{
	return (unsigned)(b - slots) * 2 * PASSES;
}

/* A reset in the command stream cannot clear a previous result on the
 * host until it executes. Read only after the *new* submission has retired,
 * never just because a query appears available. Never use WAIT_BIT. */
static void retire(struct batch *b)
{
	uint64_t ticks[2 * PASSES];
	if (b->submitted && b->count) {
		VkResult r = vkGetQueryPoolResults(device, pool, first(b), 2 * b->count,
		                                   sizeof(ticks), ticks, sizeof(*ticks), VK_QUERY_RESULT_64_BIT);
		if (r == VK_SUCCESS) {
			for (unsigned i = 0; i < b->count; i++) {
				const struct pass *p = b->passes + i;
				uint64_t delta = (ticks[2*i + 1] - ticks[2*i]) & mask;
				interval(b->frame, b->id, i, p->label, p->cpu,
				         (uint64_t)(delta * period + 0.5), p->x, p->y, p->z);
			}
		} else {
			dropped += b->count;
			fprintf(stderr, "gpu-time: unavailable batch %u (VkResult %d)\n", b->id, r);
		}
	}
	b->cmd = VK_NULL_HANDLE;
}

static VkResult reset(VkCommandBuffer cmd, VkCommandBufferResetFlags flags)
{
	VkResult r = vkResetCommandBuffer(cmd, flags);
	struct batch *b = find(cmd);
	if (b && r == VK_SUCCESS)
		retire(b);
	return r;
}

static VkResult submit(VkQueue queue, uint32_t count, const VkSubmitInfo *infos, VkFence fence)
{
	stamp t = now();
	VkResult r = vkQueueSubmit(queue, count, infos, fence);
	api("driver", "vkQueueSubmit", t);
	if (r == VK_SUCCESS) {
		for (uint32_t i = 0; i < count; i++) {
			for (uint32_t j = 0; j < infos[i].commandBufferCount; j++) {
				struct batch *b = find(infos[i].pCommandBuffers[j]);
				if (b)
					b->submitted = true;
			}
		}
	}
	return r;
}

static VkResult wait_fences(VkDevice dev, uint32_t count, const VkFence *fences, VkBool32 all, uint64_t timeout)
{
	stamp t = now();
	VkResult r = vkWaitForFences(dev, count, fences, all, timeout);
	api(timeout ? "wait" : "poll", "vkWaitForFences", t);
	return r;
}

static VkResult idle(VkDevice dev)
{
	stamp t = now();
	VkResult r = vkDeviceWaitIdle(dev);
	api("wait", "vkDeviceWaitIdle", t);
	return r;
}

static void begin(VkCommandBuffer cmd, const char *label, unsigned x, unsigned y, unsigned z)
{
	if (!pool)
		return;
	struct batch *b = find(cmd);
	if (!b) {
		b = find(VK_NULL_HANDLE);
		if (!b) {
			dropped++;
			return;
		}
		b->cmd = cmd;
		b->frame = *host;
		b->id = ++batches;
		b->submitted = false;
		b->count = 0;
		vkCmdResetQueryPool(cmd, pool, first(b), 2 * PASSES);
	}
	if (b->count == PASSES) {
		dropped++;
		return;
	}
	vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, first(b) + 2*b->count);
	b->passes[b->count] = (struct pass){label, x, y, z, now()};
}

static void end(VkCommandBuffer cmd)
{
	struct batch *b = find(cmd);
	if (!b || b->count == PASSES)
		return;
	struct pass *p = b->passes + b->count;
	p->cpu = elapsed(p->cpu, now());
	vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, first(b) + 2*b->count + 1);
	b->count++;
}

static void begin_render(VkCommandBuffer cmd, const VkRenderPassBeginInfo *info, VkSubpassContents contents)
{
	begin(cmd, "render", info->renderArea.extent.width, info->renderArea.extent.height, 0);
	vkCmdBeginRenderPass(cmd, info, contents);
}

static void end_render(VkCommandBuffer cmd)
{
	vkCmdEndRenderPass(cmd);
	end(cmd);
}

static void dispatch(VkCommandBuffer cmd, uint32_t x, uint32_t y, uint32_t z)
{
	begin(cmd, "dispatch", x, y, z);
	vkCmdDispatch(cmd, x, y, z);
	end(cmd);
}

static void indirect(VkCommandBuffer cmd, VkBuffer buf, VkDeviceSize offset)
{
	begin(cmd, "dispatch_indirect", 0, 0, 0);
	vkCmdDispatchIndirect(cmd, buf, offset);
	end(cmd);
}

static void destroy(VkDevice dev, const VkAllocationCallbacks *allocator)
{
	/* SDL has drained submissions before device destruction. */
	if (pool) {
		for (int i = 0; i < BUFFERS; i++)
			if (slots[i].cmd)
				retire(slots + i);
		vkDestroyQueryPool(dev, pool, NULL);
		pool = VK_NULL_HANDLE;
	}
	device = VK_NULL_HANDLE;
	vkDestroyDevice(dev, allocator);
}

static VkResult create(VkPhysicalDevice gpu, const VkDeviceCreateInfo *info,
                       const VkAllocationCallbacks *allocator, VkDevice *out_device)
{
	VkResult r = vkCreateDevice(gpu, info, allocator, out_device);
	if (r != VK_SUCCESS || device)
		return r;
	start_trace();
	device = *out_device;
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(gpu, &props);
	period = props.limits.timestampPeriod;
	uint32_t n = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, NULL);
	VkQueueFamilyProperties *families = calloc(n, sizeof(*families));
	unsigned bits = 0;
	if (families && info->queueCreateInfoCount == 1) {
		vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families);
		bits = families[info->pQueueCreateInfos[0].queueFamilyIndex].timestampValidBits;
	}
	free(families);
	if (!bits || period <= 0) {
		fprintf(stderr, "gpu-time: no supported Vulkan timestamp queue\n");
		return r;
	}
	mask = UINT64_MAX >> (64 - bits);
	VkQueryPoolCreateInfo qi = {
		.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
		.queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = BUFFERS * PASSES * 2
	};
	VkQueryPool allocated;
	VkResult qr = vkCreateQueryPool(device, &qi, NULL, &allocated);
	if (qr == VK_SUCCESS) {
		pool = allocated;
		fprintf(stderr, "gpu-time: Vulkan timestamp bits=%u period=%g ns\n", bits, period);
	} else {
		fprintf(stderr, "gpu-time: vkCreateQueryPool failed (%d)\n", qr);
	}
	return r;
}

#define HOOK(symbol, wrapper) if (!strcmp(name, #symbol)) return (PFN_vkVoidFunction)wrapper

static PFN_vkVoidFunction device_proc(VkDevice dev, const char *name)
{
	if (dev == device) {
		HOOK(vkDestroyDevice, destroy);
		HOOK(vkResetCommandBuffer, reset);
		HOOK(vkQueueSubmit, submit);
		HOOK(vkWaitForFences, wait_fences);
		HOOK(vkDeviceWaitIdle, idle);
		HOOK(vkCmdBeginRenderPass, begin_render);
		HOOK(vkCmdEndRenderPass, end_render);
		HOOK(vkCmdDispatch, dispatch);
		HOOK(vkCmdDispatchIndirect, indirect);
	}
	return vkGetDeviceProcAddr(dev, name);
}

PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char *name)
{
	static PFN_vkGetInstanceProcAddr next;
	if (!next)
		next = dlsym(RTLD_NEXT, "vkGetInstanceProcAddr");
	if (instance) {
		HOOK(vkCreateDevice, create);
		HOOK(vkGetDeviceProcAddr, device_proc);
	}
	return next(instance, name);
}
