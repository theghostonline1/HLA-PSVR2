/*
 * PS5XR - Vulkan: XR_KHR_vulkan_enable2 / XR_KHR_vulkan_enable, swapchains and
 * the compositor.
 *
 * The compositor copies the projection layer's two views into one of three
 * host-visible buffers, side by side, on the app's own queue. RADV on this
 * console maps direct memory at the same address for the CPU and the GPU
 * (PS5_Mesa winsys: bo->va = memory.cpu), so the mapped pointer is the address
 * Hmd2's linear T# points at. After the copy's fence, psvr2_submit hands the
 * buffer to Hmd2's reprojection with the pose it was rendered with.
 */
#include "xr_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* RADV, linked into the title. A hosted build (wineopenxr.prx) has no RADV
 * of its own: the host's driver comes through xrSetVulkanLoaderPS5XR. */
#ifndef PS5XR_HOSTED
extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name)
    __attribute__((weak));
#endif

static PFN_vkGetInstanceProcAddr gipa_of(ps5xr_instance *inst)
{
    if (inst && inst->vk_gipa)
        return inst->vk_gipa;
    if (g_host_vk_gipa)
        return g_host_vk_gipa;
#ifdef PS5XR_HOSTED
    return NULL;
#else
    return (PFN_vkGetInstanceProcAddr)vk_icdGetInstanceProcAddr;
#endif
}

/* -- graphics requirements and device creation ------------------------------------ */
static XrResult XRAPI_CALL x_GetVulkanGraphicsRequirementsKHR(XrInstance instance, XrSystemId id,
                                                              XrGraphicsRequirementsVulkanKHR *req)
{
    if (!inst_get(instance))
        return XR_ERROR_HANDLE_INVALID;
    if (id != PS5XR_SYSTEM_ID)
        return XR_ERROR_SYSTEM_INVALID;
    req->minApiVersionSupported = XR_MAKE_VERSION(1, 0, 0);
    req->maxApiVersionSupported = XR_MAKE_VERSION(1, 4, 0);
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL x_CreateVulkanInstanceKHR(XrInstance instance, const XrVulkanInstanceCreateInfoKHR *info,
                                                     VkInstance *out, VkResult *vkr)
{
    ps5xr_instance *inst = inst_get(instance);
    if (!inst)
        return XR_ERROR_HANDLE_INVALID;
    if (info->systemId != PS5XR_SYSTEM_ID)
        return XR_ERROR_SYSTEM_INVALID;
    PFN_vkGetInstanceProcAddr gipa = info->pfnGetInstanceProcAddr ? info->pfnGetInstanceProcAddr : gipa_of(NULL);
    if (!gipa)
        return XR_ERROR_RUNTIME_FAILURE;
    inst->vk_gipa = gipa;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (!create)
        return XR_ERROR_RUNTIME_FAILURE;
    *vkr = create(info->vulkanCreateInfo, info->vulkanAllocator, out);
    if (*vkr == VK_SUCCESS)
        inst->vk_inst = *out;
    XRLOG("vulkan: instance -> %d", *vkr);
    return XR_SUCCESS;
}

static VkPhysicalDevice first_device(PFN_vkGetInstanceProcAddr gipa, VkInstance vki)
{
    PFN_vkEnumeratePhysicalDevices en = (PFN_vkEnumeratePhysicalDevices)gipa(vki, "vkEnumeratePhysicalDevices");
    uint32_t n = 1;
    VkPhysicalDevice dev = VK_NULL_HANDLE;
    if (!en || en(vki, &n, &dev) < 0 || !n)
        return VK_NULL_HANDLE;
    return dev;
}

static XrResult XRAPI_CALL x_GetVulkanGraphicsDevice2KHR(XrInstance instance, const XrVulkanGraphicsDeviceGetInfoKHR *info,
                                                         VkPhysicalDevice *dev)
{
    ps5xr_instance *inst = inst_get(instance);
    if (!inst)
        return XR_ERROR_HANDLE_INVALID;
    PFN_vkGetInstanceProcAddr gipa = gipa_of(inst);
    inst->vk_inst = info->vulkanInstance;
    *dev = gipa ? first_device(gipa, info->vulkanInstance) : VK_NULL_HANDLE;
    return *dev ? XR_SUCCESS : XR_ERROR_RUNTIME_FAILURE;
}

static XrResult XRAPI_CALL x_GetVulkanGraphicsDeviceKHR(XrInstance instance, XrSystemId id, VkInstance vki,
                                                        VkPhysicalDevice *dev)
{
    (void)id;
    XrVulkanGraphicsDeviceGetInfoKHR info = {XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    info.systemId = PS5XR_SYSTEM_ID;
    info.vulkanInstance = vki;
    return x_GetVulkanGraphicsDevice2KHR(instance, &info, dev);
}

static XrResult XRAPI_CALL x_CreateVulkanDeviceKHR(XrInstance instance, const XrVulkanDeviceCreateInfoKHR *info,
                                                   VkDevice *out, VkResult *vkr)
{
    ps5xr_instance *inst = inst_get(instance);
    if (!inst)
        return XR_ERROR_HANDLE_INVALID;
    PFN_vkGetInstanceProcAddr gipa = info->pfnGetInstanceProcAddr ? info->pfnGetInstanceProcAddr : gipa_of(inst);
    /* vkCreateDevice is an instance-level command: look it up on the instance. */
    PFN_vkCreateDevice create = (PFN_vkCreateDevice)gipa(inst->vk_inst, "vkCreateDevice");
    if (!create)
        return XR_ERROR_RUNTIME_FAILURE;
    *vkr = create(info->vulkanPhysicalDevice, info->vulkanCreateInfo, info->vulkanAllocator, out);
    XRLOG("vulkan: device -> %d", *vkr);
    return XR_SUCCESS;
}

/* XR_KHR_vulkan_enable: the app creates the instance and the device itself and
 * needs nothing extra from them. */
static XrResult empty_string(uint32_t cap, uint32_t *count, char *buffer)
{
    *count = 1;
    if (!cap)
        return XR_SUCCESS;
    buffer[0] = 0;
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL x_GetVulkanInstanceExtensionsKHR(XrInstance instance, XrSystemId id, uint32_t cap,
                                                            uint32_t *count, char *buffer)
{
    (void)id;
    if (!inst_get(instance))
        return XR_ERROR_HANDLE_INVALID;
    return empty_string(cap, count, buffer);
}

static XrResult XRAPI_CALL x_GetVulkanDeviceExtensionsKHR(XrInstance instance, XrSystemId id, uint32_t cap,
                                                          uint32_t *count, char *buffer)
{
    (void)id;
    if (!inst_get(instance))
        return XR_ERROR_HANDLE_INVALID;
    return empty_string(cap, count, buffer);
}

/* -- session ------------------------------------------------------------------------ */
#define LOAD_DEV(name) s->vk.name = (PFN_vk##name)s->vk.GetDeviceProcAddr(s->vk_device, "vk" #name)

XrResult vk_session_init(ps5xr_session *s, const XrGraphicsBindingVulkanKHR *b)
{
    if (!b->instance || !b->physicalDevice || !b->device)
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    PFN_vkGetInstanceProcAddr gipa = gipa_of(s->inst);
    if (!gipa)
        return XR_ERROR_RUNTIME_FAILURE;
    s->vk_instance = b->instance;
    s->vk_phys = b->physicalDevice;
    s->vk_device = b->device;
    s->queue_family = b->queueFamilyIndex;
    s->queue_index = b->queueIndex;
    s->vk.GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)gipa(b->instance, "vkGetDeviceProcAddr");
    s->vk.GetPhysicalDeviceMemoryProperties =
        (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(b->instance, "vkGetPhysicalDeviceMemoryProperties");
    s->vk.GetPhysicalDeviceFormatProperties =
        (PFN_vkGetPhysicalDeviceFormatProperties)gipa(b->instance, "vkGetPhysicalDeviceFormatProperties");
    if (!s->vk.GetDeviceProcAddr || !s->vk.GetPhysicalDeviceMemoryProperties)
        return XR_ERROR_RUNTIME_FAILURE;
    LOAD_DEV(CreateImage); LOAD_DEV(DestroyImage); LOAD_DEV(GetImageMemoryRequirements);
    LOAD_DEV(AllocateMemory); LOAD_DEV(FreeMemory); LOAD_DEV(BindImageMemory);
    LOAD_DEV(CreateBuffer); LOAD_DEV(DestroyBuffer); LOAD_DEV(GetBufferMemoryRequirements);
    LOAD_DEV(BindBufferMemory); LOAD_DEV(MapMemory);
    LOAD_DEV(CreateCommandPool); LOAD_DEV(DestroyCommandPool); LOAD_DEV(AllocateCommandBuffers);
    LOAD_DEV(BeginCommandBuffer); LOAD_DEV(EndCommandBuffer); LOAD_DEV(ResetCommandBuffer);
    LOAD_DEV(CmdPipelineBarrier); LOAD_DEV(CmdCopyImageToBuffer); LOAD_DEV(CmdBlitImage);
    LOAD_DEV(CmdClearColorImage); LOAD_DEV(CmdFillBuffer);
    LOAD_DEV(CreateFence); LOAD_DEV(DestroyFence); LOAD_DEV(WaitForFences); LOAD_DEV(ResetFences);
    LOAD_DEV(GetFenceStatus); LOAD_DEV(QueueSubmit); LOAD_DEV(GetDeviceQueue); LOAD_DEV(DeviceWaitIdle);
    if (!s->vk.QueueSubmit || !s->vk.CmdCopyImageToBuffer)
        return XR_ERROR_RUNTIME_FAILURE;
    s->vk.GetDeviceQueue(s->vk_device, s->queue_family, s->queue_index, &s->queue);
    s->vk.GetPhysicalDeviceMemoryProperties(s->vk_phys, &s->memprops);
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = s->queue_family;
    if (s->vk.CreateCommandPool(s->vk_device, &pi, NULL, &s->cmd_pool) != VK_SUCCESS)
        return XR_ERROR_RUNTIME_FAILURE;
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = s->cmd_pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = OUT_BUFFERS;
    if (s->vk.AllocateCommandBuffers(s->vk_device, &ai, s->cmd) != VK_SUCCESS)
        return XR_ERROR_RUNTIME_FAILURE;
    for (int i = 0; i < OUT_BUFFERS; i++) {
        VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (s->vk.CreateFence(s->vk_device, &fi, NULL, &s->fence[i]) != VK_SUCCESS)
            return XR_ERROR_RUNTIME_FAILURE;
    }
    XRLOG("vulkan: session on queue family %u index %u, %u memory types", s->queue_family, s->queue_index,
          s->memprops.memoryTypeCount);
    return XR_SUCCESS;
}

static int32_t memory_type(ps5xr_session *s, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags prefer)
{
    int32_t found = -1;
    for (uint32_t i = 0; i < s->memprops.memoryTypeCount; i++) {
        if (!(bits & (1u << i)))
            continue;
        VkMemoryPropertyFlags f = s->memprops.memoryTypes[i].propertyFlags;
        if ((f & want) != want)
            continue;
        if ((f & prefer) == prefer)
            return (int32_t)i;
        if (found < 0)
            found = (int32_t)i;
    }
    return found;
}

/* A one-off command buffer, waited for. */
static VkResult run_once(ps5xr_session *s, void (*record)(ps5xr_session *, VkCommandBuffer, void *), void *user)
{
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = s->cmd_pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb;
    VkResult r = s->vk.AllocateCommandBuffers(s->vk_device, &ai, &cb);
    if (r != VK_SUCCESS)
        return r;
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    s->vk.BeginCommandBuffer(cb, &bi);
    record(s, cb, user);
    s->vk.EndCommandBuffer(cb);
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    s->vk.CreateFence(s->vk_device, &fi, NULL, &fence);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    r = s->vk.QueueSubmit(s->queue, 1, &si, fence);
    if (r == VK_SUCCESS)
        r = s->vk.WaitForFences(s->vk_device, 1, &fence, VK_TRUE, 2000000000ull);
    s->vk.DestroyFence(s->vk_device, fence, NULL);
    return r;
}

static void record_clear_scratch(ps5xr_session *s, VkCommandBuffer cb, void *user)
{
    (void)user;
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = 0;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = s->scratch;
    b.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2};
    s->vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                             NULL, 1, &b);
}

static XrResult make_scratch(ps5xr_session *s, VkFormat format)
{
    if (s->scratch && s->scratch_format == format)
        return XR_SUCCESS;
    if (s->scratch) {
        s->vk.DeviceWaitIdle(s->vk_device);
        s->vk.DestroyImage(s->vk_device, s->scratch, NULL);
        s->vk.FreeMemory(s->vk_device, s->scratch_mem, NULL);
        s->scratch = VK_NULL_HANDLE;
    }
    VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = format;
    ii.extent = (VkExtent3D){s->eye_w, s->eye_h, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 2;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (s->vk.CreateImage(s->vk_device, &ii, NULL, &s->scratch) != VK_SUCCESS)
        return XR_ERROR_RUNTIME_FAILURE;
    VkMemoryRequirements mr;
    s->vk.GetImageMemoryRequirements(s->vk_device, s->scratch, &mr);
    VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ma.allocationSize = mr.size;
    ma.memoryTypeIndex = (uint32_t)memory_type(s, mr.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (s->vk.AllocateMemory(s->vk_device, &ma, NULL, &s->scratch_mem) != VK_SUCCESS ||
        s->vk.BindImageMemory(s->vk_device, s->scratch, s->scratch_mem, 0) != VK_SUCCESS)
        return XR_ERROR_RUNTIME_FAILURE;
    s->scratch_format = format;
    run_once(s, record_clear_scratch, NULL);
    XRLOG("vulkan: scratch image %ux%u x2 format %d", s->eye_w, s->eye_h, format);
    return XR_SUCCESS;
}

XrResult vk_output_start(ps5xr_session *s)
{
    if (s->out_started)
        return XR_SUCCESS;
    if (!s->out_buf[0]) {
        eye_size(&s->eye_w, &s->eye_h);
        const VkDeviceSize size = (VkDeviceSize)s->eye_w * 2 * s->eye_h * 4;
        for (int i = 0; i < OUT_BUFFERS; i++) {
            VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size = size;
            bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (s->vk.CreateBuffer(s->vk_device, &bi, NULL, &s->out_buf[i]) != VK_SUCCESS)
                return XR_ERROR_RUNTIME_FAILURE;
            VkMemoryRequirements mr;
            s->vk.GetBufferMemoryRequirements(s->vk_device, s->out_buf[i], &mr);
            int32_t type = memory_type(s, mr.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (type < 0)
                return XR_ERROR_RUNTIME_FAILURE;
            VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ma.allocationSize = mr.size;
            ma.memoryTypeIndex = (uint32_t)type;
            if (s->vk.AllocateMemory(s->vk_device, &ma, NULL, &s->out_mem[i]) != VK_SUCCESS ||
                s->vk.BindBufferMemory(s->vk_device, s->out_buf[i], s->out_mem[i], 0) != VK_SUCCESS ||
                s->vk.MapMemory(s->vk_device, s->out_mem[i], 0, VK_WHOLE_SIZE, 0, &s->out_ptr[i]) != VK_SUCCESS)
                return XR_ERROR_RUNTIME_FAILURE;
            if ((uintptr_t)s->out_ptr[i] & 0xff) {
                XRLOG("vulkan: output buffer %d at %p is not 256-byte aligned", i, s->out_ptr[i]);
                return XR_ERROR_RUNTIME_FAILURE;
            }
            memset(s->out_ptr[i], 0, (size_t)size);
            XRLOG("vulkan: output buffer %d: %ux%u at %p (memory type %d, %lu bytes)", i, s->eye_w * 2, s->eye_h,
                  s->out_ptr[i], type, (unsigned long)mr.size);
        }
    } else {
        const size_t size = (size_t)s->eye_w * 2 * s->eye_h * 4;
        for (int i = 0; i < OUT_BUFFERS; i++)
            if (s->out_ptr[i])
                memset(s->out_ptr[i], 0, size);
    }
    if (psvr2_output_start(s->eye_w, s->eye_h, s->out_ptr, OUT_BUFFERS, s->mode) != 0)
        return XR_ERROR_RUNTIME_FAILURE;
    s->out_started = true;
    s->out_index = 0;
    return XR_SUCCESS;
}

void vk_session_destroy(ps5xr_session *s)
{
    if (!s->vk_device || !s->vk.DeviceWaitIdle)
        return;
    s->vk.DeviceWaitIdle(s->vk_device);
    vk_swapchain_destroy_all(s);
    for (int i = 0; i < OUT_BUFFERS; i++) {
        if (s->out_buf[i])
            s->vk.DestroyBuffer(s->vk_device, s->out_buf[i], NULL);
        if (s->out_mem[i])
            s->vk.FreeMemory(s->vk_device, s->out_mem[i], NULL);
        if (s->fence[i])
            s->vk.DestroyFence(s->vk_device, s->fence[i], NULL);
    }
    if (s->scratch) {
        s->vk.DestroyImage(s->vk_device, s->scratch, NULL);
        s->vk.FreeMemory(s->vk_device, s->scratch_mem, NULL);
    }
    if (s->cmd_pool)
        s->vk.DestroyCommandPool(s->vk_device, s->cmd_pool, NULL);
}

/* -- swapchains ------------------------------------------------------------------ */
static const int64_t kColorFormats[] = {
    VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM,
    /* D3D11 games' own back-buffer formats, which UEVR and REFramework copy
     * into the swapchain; they reach Hmd2 through the scratch blit. */
    VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_R16G16B16A16_SFLOAT,
};
static const int64_t kDepthFormats[] = {
    VK_FORMAT_D32_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_X8_D24_UNORM_PACK32,
    VK_FORMAT_D16_UNORM,
};

static bool is_depth(VkFormat f)
{
    for (size_t i = 0; i < sizeof kDepthFormats / sizeof *kDepthFormats; i++)
        if (kDepthFormats[i] == f)
            return true;
    return false;
}

static bool format_ok(ps5xr_session *s, VkFormat f)
{
    VkFormatProperties p;
    memset(&p, 0, sizeof p);
    if (s->vk.GetPhysicalDeviceFormatProperties)
        s->vk.GetPhysicalDeviceFormatProperties(s->vk_phys, f, &p);
    else
        return true;
    return is_depth(f) ? (p.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0
                       : (p.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
}

static XrResult XRAPI_CALL x_EnumerateSwapchainFormats(XrSession session, uint32_t cap, uint32_t *count, int64_t *formats)
{
    ps5xr_session *s = sess_get(session);
    if (!s)
        return XR_ERROR_HANDLE_INVALID;
    int64_t all[16];
    uint32_t n = 0;
    for (size_t i = 0; i < sizeof kColorFormats / sizeof *kColorFormats; i++)
        if (format_ok(s, (VkFormat)kColorFormats[i]))
            all[n++] = kColorFormats[i];
    for (size_t i = 0; i < sizeof kDepthFormats / sizeof *kDepthFormats; i++)
        if (format_ok(s, (VkFormat)kDepthFormats[i]))
            all[n++] = kDepthFormats[i];
    *count = n;
    if (!cap)
        return XR_SUCCESS;
    if (cap < n)
        return XR_ERROR_SIZE_INSUFFICIENT;
    memcpy(formats, all, n * sizeof *formats);
    return XR_SUCCESS;
}

typedef struct { ps5xr_swapchain *sc; } init_layouts_t;

static void record_init_layouts(ps5xr_session *s, VkCommandBuffer cb, void *user)
{
    ps5xr_swapchain *sc = ((init_layouts_t *)user)->sc;
    const bool depth = is_depth(sc->format);
    VkImageMemoryBarrier b[MAX_SWAPCHAIN_IMAGES];
    for (uint32_t i = 0; i < sc->count; i++) {
        VkImageMemoryBarrier *x = &b[i];
        memset(x, 0, sizeof *x);
        x->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        x->dstAccessMask = depth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        x->oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        x->newLayout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        x->srcQueueFamilyIndex = x->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        x->image = sc->images[i];
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        if (depth) {
            aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            if (sc->format == VK_FORMAT_D24_UNORM_S8_UINT || sc->format == VK_FORMAT_D32_SFLOAT_S8_UINT)
                aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
        }
        x->subresourceRange = (VkImageSubresourceRange){aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    }
    s->vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0,
                             NULL, sc->count, b);
}

static XrResult XRAPI_CALL x_CreateSwapchain(XrSession session, const XrSwapchainCreateInfo *info, XrSwapchain *out)
{
    ps5xr_session *s = sess_get(session);
    if (!s)
        return XR_ERROR_HANDLE_INVALID;
    const VkFormat format = (VkFormat)info->format;
    bool known = false;
    for (size_t i = 0; i < sizeof kColorFormats / sizeof *kColorFormats; i++)
        known |= kColorFormats[i] == format;
    known |= is_depth(format);
    if (!known)
        return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
    if (info->sampleCount > 1)
        return XR_ERROR_FEATURE_UNSUPPORTED;
    /* The GPU takes 2D images up to 16384. A game that renders both eyes side by side (Half-Life: Alyx
     * through OpenComposite: 4884x2521) asks for more than 4096 across. */
    if (!info->width || !info->height || info->width > PS5XR_MAX_SWAPCHAIN_SIZE ||
        info->height > PS5XR_MAX_SWAPCHAIN_SIZE || !info->arraySize ||
        (info->faceCount != 1 && info->faceCount != 6))
        return XR_ERROR_VALIDATION_FAILURE;
    ps5xr_swapchain *sc = calloc(1, sizeof *sc);
    if (!sc)
        return XR_ERROR_OUT_OF_MEMORY;
    sc->magic = MAGIC_SWAPCHAIN;
    sc->session = s;
    sc->format = format;
    sc->width = info->width;
    sc->height = info->height;
    sc->layers = info->arraySize;
    sc->faces = info->faceCount;
    sc->mips = info->mipCount ? info->mipCount : 1;
    sc->samples = info->sampleCount ? info->sampleCount : 1;
    sc->usage = info->usageFlags;
    sc->is_static = (info->createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
    sc->count = sc->is_static ? 1 : MAX_SWAPCHAIN_IMAGES;
    sc->waited = -1;
    sc->last_released = -1;
    const bool depth = is_depth(format);
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_INPUT_ATTACHMENT_BIT_KHR) usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    if (depth)
        usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    else
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    for (uint32_t i = 0; i < sc->count; i++) {
        VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.flags = info->faceCount == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
        if (info->usageFlags & XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT)
            ii.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = format;
        ii.extent = (VkExtent3D){info->width, info->height, 1};
        ii.mipLevels = sc->mips;
        ii.arrayLayers = info->arraySize * info->faceCount;
        ii.samples = (VkSampleCountFlagBits)sc->samples;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = usage;
        ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult r = s->vk.CreateImage(s->vk_device, &ii, NULL, &sc->images[i]);
        if (r != VK_SUCCESS) {
            XRLOG("vulkan: swapchain image -> %d", r);
            goto fail;
        }
        VkMemoryRequirements mr;
        s->vk.GetImageMemoryRequirements(s->vk_device, sc->images[i], &mr);
        VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ma.allocationSize = mr.size;
        int32_t type = memory_type(s, mr.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (type < 0)
            goto fail;
        ma.memoryTypeIndex = (uint32_t)type;
        if (s->vk.AllocateMemory(s->vk_device, &ma, NULL, &sc->memory[i]) != VK_SUCCESS ||
            s->vk.BindImageMemory(s->vk_device, sc->images[i], sc->memory[i], 0) != VK_SUCCESS)
            goto fail;
    }
    init_layouts_t u = {sc};
    run_once(s, record_init_layouts, &u);
    sc->next = s->swapchains;
    s->swapchains = sc;
    *out = (XrSwapchain)sc;
    XRLOG("swapchain %ux%u x%u layers, format %d, %u samples, %u images", sc->width, sc->height, sc->layers,
          sc->format, sc->samples, sc->count);
    return XR_SUCCESS;
fail:
    for (uint32_t i = 0; i < sc->count; i++) {
        if (sc->images[i])
            s->vk.DestroyImage(s->vk_device, sc->images[i], NULL);
        if (sc->memory[i])
            s->vk.FreeMemory(s->vk_device, sc->memory[i], NULL);
    }
    free(sc);
    return XR_ERROR_RUNTIME_FAILURE;
}

static ps5xr_swapchain *sc_get(XrSwapchain h)
{
    ps5xr_swapchain *sc = (ps5xr_swapchain *)h;
    return sc && sc->magic == MAGIC_SWAPCHAIN ? sc : NULL;
}

static void sc_free(ps5xr_session *s, ps5xr_swapchain *sc)
{
    for (uint32_t i = 0; i < sc->count; i++) {
        s->vk.DestroyImage(s->vk_device, sc->images[i], NULL);
        s->vk.FreeMemory(s->vk_device, sc->memory[i], NULL);
    }
    sc->magic = 0;
    free(sc);
}

void vk_swapchain_destroy_all(ps5xr_session *s)
{
    for (ps5xr_swapchain *sc = s->swapchains, *n; sc; sc = n) {
        n = sc->next;
        sc_free(s, sc);
    }
    s->swapchains = NULL;
}

static XrResult XRAPI_CALL x_DestroySwapchain(XrSwapchain h)
{
    ps5xr_swapchain *sc = sc_get(h);
    if (!sc)
        return XR_ERROR_HANDLE_INVALID;
    ps5xr_session *s = sc->session;
    s->vk.DeviceWaitIdle(s->vk_device);
    for (ps5xr_swapchain **p = &s->swapchains; *p; p = &(*p)->next)
        if (*p == sc) {
            *p = sc->next;
            break;
        }
    sc_free(s, sc);
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL x_EnumerateSwapchainImages(XrSwapchain h, uint32_t cap, uint32_t *count,
                                                      XrSwapchainImageBaseHeader *images)
{
    ps5xr_swapchain *sc = sc_get(h);
    if (!sc)
        return XR_ERROR_HANDLE_INVALID;
    *count = sc->count;
    if (!cap)
        return XR_SUCCESS;
    if (cap < sc->count)
        return XR_ERROR_SIZE_INSUFFICIENT;
    XrSwapchainImageVulkanKHR *v = (XrSwapchainImageVulkanKHR *)images;
    for (uint32_t i = 0; i < sc->count; i++) {
        if (v[i].type != XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR)
            return XR_ERROR_VALIDATION_FAILURE;
        v[i].image = sc->images[i];
    }
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL x_AcquireSwapchainImage(XrSwapchain h, const XrSwapchainImageAcquireInfo *info, uint32_t *index)
{
    (void)info;
    ps5xr_swapchain *sc = sc_get(h);
    if (!sc)
        return XR_ERROR_HANDLE_INVALID;
    if (sc->acquired_count >= sc->count)
        return XR_ERROR_CALL_ORDER_INVALID;
    if (sc->is_static && sc->released_once)
        return XR_ERROR_CALL_ORDER_INVALID;
    *index = sc->next_acquire;
    sc->acquired[(sc->next_acquire) % MAX_SWAPCHAIN_IMAGES] = *index;
    sc->acquired_count++;
    sc->next_acquire = (sc->next_acquire + 1) % sc->count;
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL x_WaitSwapchainImage(XrSwapchain h, const XrSwapchainImageWaitInfo *info)
{
    (void)info;
    ps5xr_swapchain *sc = sc_get(h);
    if (!sc)
        return XR_ERROR_HANDLE_INVALID;
    if (!sc->acquired_count || sc->waited >= 0)
        return XR_ERROR_CALL_ORDER_INVALID;
    /* The oldest acquired image; its previous contents were copied out at the
     * xrEndFrame that showed it, which waited for the copy. */
    sc->waited = (int32_t)((sc->next_acquire + sc->count - sc->acquired_count) % sc->count);
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL x_ReleaseSwapchainImage(XrSwapchain h, const XrSwapchainImageReleaseInfo *info)
{
    (void)info;
    ps5xr_swapchain *sc = sc_get(h);
    if (!sc)
        return XR_ERROR_HANDLE_INVALID;
    if (sc->waited < 0)
        return XR_ERROR_CALL_ORDER_INVALID;
    sc->last_released = sc->waited;
    sc->waited = -1;
    sc->acquired_count--;
    sc->released_once = true;
    return XR_SUCCESS;
}

/* -- compositor ----------------------------------------------------------------- */
static void tangents(const XrFovf *f, float t[4])
{
    t[0] = tanf(-f->angleLeft);
    t[1] = tanf(f->angleRight);
    t[2] = tanf(f->angleUp);
    t[3] = tanf(-f->angleDown);
}

static void image_barrier(ps5xr_session *s, VkCommandBuffer cb, VkImage img, uint32_t layer, VkImageLayout from,
                          VkImageLayout to, VkAccessFlags src_access, VkAccessFlags dst_access,
                          VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
    s->vk.CmdPipelineBarrier(cb, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}

static bool rgba_order(VkFormat f)
{
    return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_R8G8B8A8_UNORM;
}

XrResult vk_compose(ps5xr_session *s, const XrFrameEndInfo *info, int *buf_out, float tan_l[4], float tan_r[4],
                    xpose view_pose[2], XrSpace *view_space)
{
    *buf_out = -1;
    if (!s->out_started)
        return XR_SUCCESS;
    const XrCompositionLayerProjection *proj = NULL;
    static bool said_other;
    for (uint32_t i = 0; i < info->layerCount; i++) {
        const XrCompositionLayerBaseHeader *l = info->layers[i];
        if (l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION && !proj)
            proj = (const XrCompositionLayerProjection *)l;
        else if (!said_other) {
            said_other = true;
            XRLOG("compositor: layer type %d not composed (only the first projection layer is shown)", l->type);
        }
    }
    if (!proj)
        return XR_SUCCESS;
    if (proj->viewCount != 2)
        return XR_ERROR_VALIDATION_FAILURE;
    ps5xr_swapchain *src[2];
    for (int e = 0; e < 2; e++) {
        const XrSwapchainSubImage *si = &proj->views[e].subImage;
        src[e] = sc_get(si->swapchain);
        if (!src[e])
            return XR_ERROR_HANDLE_INVALID;
        if (src[e]->last_released < 0)
            return XR_ERROR_LAYER_INVALID;
        if (si->imageArrayIndex >= src[e]->layers)
            return XR_ERROR_VALIDATION_FAILURE;
        if (si->imageRect.offset.x < 0 || si->imageRect.offset.y < 0 ||
            si->imageRect.offset.x + si->imageRect.extent.width > (int32_t)src[e]->width ||
            si->imageRect.offset.y + si->imageRect.extent.height > (int32_t)src[e]->height ||
            si->imageRect.extent.width <= 0 || si->imageRect.extent.height <= 0)
            return XR_ERROR_SWAPCHAIN_RECT_INVALID;
        tangents(&proj->views[e].fov, e ? tan_r : tan_l);
        view_pose[e] = xp_from_xr(&proj->views[e].pose);
    }
    *view_space = proj->space;

    const int buf = s->out_index;
    s->out_index = (s->out_index + 1) % OUT_BUFFERS;
    VkCommandBuffer cb = s->cmd[buf];
    s->vk.ResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    s->vk.BeginCommandBuffer(cb, &bi);
    const VkPipelineStageFlags prior = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    const VkAccessFlags prior_access = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    for (int e = 0; e < 2; e++) {
        const XrSwapchainSubImage *si = &proj->views[e].subImage;
        ps5xr_swapchain *sc = src[e];
        VkImage img = sc->images[sc->last_released];
        const uint32_t layer = si->imageArrayIndex;
        const bool direct = rgba_order(sc->format) && sc->samples == 1 &&
                            (uint32_t)si->imageRect.extent.width == s->eye_w &&
                            (uint32_t)si->imageRect.extent.height == s->eye_h;
        image_barrier(s, cb, img, layer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      prior_access, VK_ACCESS_TRANSFER_READ_BIT, prior, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy;
        memset(&copy, 0, sizeof copy);
        copy.bufferOffset = (VkDeviceSize)e * s->eye_w * 4;
        copy.bufferRowLength = s->eye_w * 2;
        copy.bufferImageHeight = s->eye_h;
        copy.imageExtent = (VkExtent3D){s->eye_w, s->eye_h, 1};
        if (direct) {
            copy.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
            copy.imageOffset = (VkOffset3D){si->imageRect.offset.x, si->imageRect.offset.y, 0};
            s->vk.CmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->out_buf[buf], 1, &copy);
        } else {
            /* Scale and swizzle through the scratch image (same sRGB-ness, so
             * the stored values stay as the app wrote them). */
            /* Float images hold linear light, so they are encoded to sRGB on the
             * way into the scratch image. */
            const bool srgb = sc->format == VK_FORMAT_R8G8B8A8_SRGB || sc->format == VK_FORMAT_B8G8R8A8_SRGB ||
                              sc->format == VK_FORMAT_R16G16B16A16_SFLOAT;
            if (XR_FAILED(make_scratch(s, srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM))) {
                s->vk.EndCommandBuffer(cb);
                return XR_ERROR_RUNTIME_FAILURE;
            }
            image_barrier(s, cb, s->scratch, (uint32_t)e, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkImageBlit blit;
            memset(&blit, 0, sizeof blit);
            blit.srcSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
            blit.srcOffsets[0] = (VkOffset3D){si->imageRect.offset.x, si->imageRect.offset.y, 0};
            blit.srcOffsets[1] = (VkOffset3D){si->imageRect.offset.x + si->imageRect.extent.width,
                                              si->imageRect.offset.y + si->imageRect.extent.height, 1};
            blit.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)e, 1};
            blit.dstOffsets[1] = (VkOffset3D){(int32_t)s->eye_w, (int32_t)s->eye_h, 1};
            s->vk.CmdBlitImage(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->scratch,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            image_barrier(s, cb, s->scratch, (uint32_t)e, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            copy.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)e, 1};
            s->vk.CmdCopyImageToBuffer(cb, s->scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->out_buf[buf], 1, &copy);
        }
        image_barrier(s, cb, img, layer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }
    VkBufferMemoryBarrier bb = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    bb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    bb.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;
    bb.srcQueueFamilyIndex = bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bb.buffer = s->out_buf[buf];
    bb.size = VK_WHOLE_SIZE;
    s->vk.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0, 0, NULL, 1, &bb, 0, NULL);
    s->vk.EndCommandBuffer(cb);
    s->vk.ResetFences(s->vk_device, 1, &s->fence[buf]);
    VkSubmitInfo sub = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    sub.commandBufferCount = 1;
    sub.pCommandBuffers = &cb;
    const uint64_t t0 = psvr2_now_us();
    VkResult r = s->vk.QueueSubmit(s->queue, 1, &sub, s->fence[buf]);
    if (r != VK_SUCCESS) {
        XRLOG("compositor: submit -> %d", r);
        return r == VK_ERROR_DEVICE_LOST ? XR_ERROR_SESSION_LOST : XR_ERROR_RUNTIME_FAILURE;
    }
    /* The app's frame and the copy finish before Hmd2 is told about it. */
    r = s->vk.WaitForFences(s->vk_device, 1, &s->fence[buf], VK_TRUE, 500000000ull);
    const uint64_t waited = psvr2_now_us() - t0;
    static uint64_t worst, n;
    if (waited > worst)
        worst = waited;
    if (++n % 900 == 1)
        XRLOG("compositor: frame %lu, GPU wait %.2f ms (worst %.2f)", (unsigned long)n, waited / 1000.0,
              worst / 1000.0);
    if (r != VK_SUCCESS) {
        XRLOG("compositor: fence -> %d", r);
        return r == VK_ERROR_DEVICE_LOST ? XR_ERROR_SESSION_LOST : XR_SUCCESS;
    }
    *buf_out = buf;
    return XR_SUCCESS;
}

/* -- exports ----------------------------------------------------------------------- */
PFN_xrGetVulkanGraphicsRequirements2KHR ps5xr_xrGetVulkanGraphicsRequirements2KHR =
    (PFN_xrGetVulkanGraphicsRequirements2KHR)x_GetVulkanGraphicsRequirementsKHR;
PFN_xrGetVulkanGraphicsRequirementsKHR ps5xr_xrGetVulkanGraphicsRequirementsKHR = x_GetVulkanGraphicsRequirementsKHR;
PFN_xrCreateVulkanInstanceKHR ps5xr_xrCreateVulkanInstanceKHR = x_CreateVulkanInstanceKHR;
PFN_xrCreateVulkanDeviceKHR ps5xr_xrCreateVulkanDeviceKHR = x_CreateVulkanDeviceKHR;
PFN_xrGetVulkanGraphicsDevice2KHR ps5xr_xrGetVulkanGraphicsDevice2KHR = x_GetVulkanGraphicsDevice2KHR;
PFN_xrGetVulkanGraphicsDeviceKHR ps5xr_xrGetVulkanGraphicsDeviceKHR = x_GetVulkanGraphicsDeviceKHR;
PFN_xrGetVulkanInstanceExtensionsKHR ps5xr_xrGetVulkanInstanceExtensionsKHR = x_GetVulkanInstanceExtensionsKHR;
PFN_xrGetVulkanDeviceExtensionsKHR ps5xr_xrGetVulkanDeviceExtensionsKHR = x_GetVulkanDeviceExtensionsKHR;
PFN_xrEnumerateSwapchainFormats ps5xr_xrEnumerateSwapchainFormats = x_EnumerateSwapchainFormats;
PFN_xrCreateSwapchain ps5xr_xrCreateSwapchain = x_CreateSwapchain;
PFN_xrDestroySwapchain ps5xr_xrDestroySwapchain = x_DestroySwapchain;
PFN_xrEnumerateSwapchainImages ps5xr_xrEnumerateSwapchainImages = x_EnumerateSwapchainImages;
PFN_xrAcquireSwapchainImage ps5xr_xrAcquireSwapchainImage = x_AcquireSwapchainImage;
PFN_xrWaitSwapchainImage ps5xr_xrWaitSwapchainImage = x_WaitSwapchainImage;
PFN_xrReleaseSwapchainImage ps5xr_xrReleaseSwapchainImage = x_ReleaseSwapchainImage;
