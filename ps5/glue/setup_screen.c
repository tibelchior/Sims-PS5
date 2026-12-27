/* The screen of the first start: a title, what is being done, a bar and a percentage, drawn by the CPU and copied onto
 * the display through the same driver the game uses afterwards. It has its own instance and device, all destroyed
 * before the game makes its own (the driver keeps the display output open for the process). */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "host.h"

extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
int sceSystemServiceHideSplashScreen(void);

#define F(name) static PFN_##name name
F(vkCreateInstance); F(vkDestroyInstance); F(vkEnumeratePhysicalDevices); F(vkGetPhysicalDeviceMemoryProperties);
F(vkGetPhysicalDeviceSurfaceCapabilitiesKHR); F(vkGetPhysicalDeviceSurfaceSupportKHR); F(vkDestroySurfaceKHR);
F(vkCreateDevice); F(vkGetDeviceProcAddr); F(vkDestroyDevice); F(vkGetDeviceQueue); F(vkCreateSwapchainKHR);
F(vkDestroySwapchainKHR); F(vkGetSwapchainImagesKHR); F(vkAcquireNextImageKHR); F(vkQueuePresentKHR); F(vkCreateBuffer);
F(vkDestroyBuffer); F(vkGetBufferMemoryRequirements); F(vkAllocateMemory); F(vkFreeMemory); F(vkBindBufferMemory);
F(vkMapMemory); F(vkCreateCommandPool); F(vkDestroyCommandPool); F(vkAllocateCommandBuffers); F(vkBeginCommandBuffer);
F(vkEndCommandBuffer); F(vkCmdPipelineBarrier); F(vkCmdCopyBufferToImage); F(vkQueueSubmit); F(vkQueueWaitIdle);
F(vkCreateFence); F(vkDestroyFence); F(vkWaitForFences); F(vkResetFences); F(vkResetCommandPool);

static VkInstance instance;
static VkSurfaceKHR surface;
static VkDevice device;
static VkQueue queue;
static VkSwapchainKHR swapchain;
static VkImage images[8];
static VkExtent2D extent;
static VkBuffer buffer;
static VkDeviceMemory memory;
static void *mapped;
static VkCommandPool pool;
static VkCommandBuffer cb;
static VkFence fence;

#define CHECK(x) do { const VkResult r_ = (x); if (r_ < 0) { fprintf(stderr, "[setup] %s: %d\n", #x, (int)r_); goto fail; } } while (0)
int setup_screen_open(int (*make_surface)(VkInstance, VkSurfaceKHR *))
{
#define G(name) name = (PFN_##name)vk_icdGetInstanceProcAddr(instance, #name)
    G(vkCreateInstance);
    static const char *const ext[] = {"VK_KHR_surface", "VK_KHR_display"};
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app; ici.enabledExtensionCount = 2; ici.ppEnabledExtensionNames = ext;
    CHECK(vkCreateInstance(&ici, NULL, &instance));
    G(vkDestroyInstance); G(vkEnumeratePhysicalDevices); G(vkGetPhysicalDeviceMemoryProperties);
    G(vkGetPhysicalDeviceSurfaceCapabilitiesKHR); G(vkGetPhysicalDeviceSurfaceSupportKHR); G(vkDestroySurfaceKHR);
    G(vkCreateDevice); G(vkGetDeviceProcAddr);
    if (make_surface(instance, &surface)) goto fail;
    VkPhysicalDevice pd; uint32_t n = 1;
    if (vkEnumeratePhysicalDevices(instance, &n, &pd) < 0 || !n) goto fail;
    VkBool32 ok = 0;
    CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(pd, 0, surface, &ok));
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surface, &caps));
    extent = caps.currentExtent;

    const float priority = 1;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueCount = 1; qci.pQueuePriorities = &priority;
    static const char *const dext[] = {"VK_KHR_swapchain"};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci; dci.enabledExtensionCount = 1; dci.ppEnabledExtensionNames = dext;
    CHECK(vkCreateDevice(pd, &dci, NULL, &device));
#define D(name) name = (PFN_##name)vkGetDeviceProcAddr(device, #name)
    D(vkDestroyDevice); D(vkGetDeviceQueue); D(vkCreateSwapchainKHR); D(vkDestroySwapchainKHR); D(vkGetSwapchainImagesKHR);
    D(vkAcquireNextImageKHR); D(vkQueuePresentKHR); D(vkCreateBuffer); D(vkDestroyBuffer); D(vkGetBufferMemoryRequirements);
    D(vkAllocateMemory); D(vkFreeMemory); D(vkBindBufferMemory); D(vkMapMemory); D(vkCreateCommandPool);
    D(vkDestroyCommandPool); D(vkAllocateCommandBuffers); D(vkBeginCommandBuffer); D(vkEndCommandBuffer);
    D(vkCmdPipelineBarrier); D(vkCmdCopyBufferToImage); D(vkQueueSubmit); D(vkQueueWaitIdle); D(vkCreateFence);
    D(vkDestroyFence); D(vkWaitForFences); D(vkResetFences); D(vkResetCommandPool);
    vkGetDeviceQueue(device, 0, 0, &queue);

    VkSwapchainCreateInfoKHR sci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface; sci.minImageCount = 2; sci.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR; sci.imageExtent = extent; sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT; sci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; sci.presentMode = VK_PRESENT_MODE_FIFO_KHR; sci.clipped = VK_TRUE;
    CHECK(vkCreateSwapchainKHR(device, &sci, NULL, &swapchain));
    n = 8;
    CHECK(vkGetSwapchainImagesKHR(device, swapchain, &n, images));

    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = (VkDeviceSize)extent.width * extent.height * 4; bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(pd, &props);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    while (mai.memoryTypeIndex < props.memoryTypeCount &&
           (!(req.memoryTypeBits & (1u << mai.memoryTypeIndex)) || (props.memoryTypes[mai.memoryTypeIndex].propertyFlags & want) != want))
        mai.memoryTypeIndex++;
    CHECK(vkAllocateMemory(device, &mai, NULL, &memory));
    CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
    CHECK(vkAllocateCommandBuffers(device, &cai, &cb));
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(device, &fci, NULL, &fence));
    fprintf(stderr, "[setup] screen %ux%u\n", extent.width, extent.height);
    return 0;
fail:
    setup_screen_close();
    return -1;
}

static void present(void)
{
    uint32_t i = 0;
    if (vkAcquireNextImageKHR(device, swapchain, 2000000000ull, VK_NULL_HANDLE, fence, &i) < 0) return;
    vkWaitForFences(device, 1, &fence, VK_TRUE, 2000000000ull);
    vkResetFences(device, 1, &fence);
    vkResetCommandPool(device, pool, 0);
    VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(cb, &begin);
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = images[i];
    b.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy copy = {0};
    copy.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = (VkExtent3D){extent.width, extent.height, 1};
    vkCmdCopyBufferToImage(cb, buffer, images[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    vkEndCommandBuffer(cb);
    VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1; submit.pCommandBuffers = &cb;
    vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue);
    VkPresentInfoKHR p = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    p.swapchainCount = 1; p.pSwapchains = &swapchain; p.pImageIndices = &i;
    vkQueuePresentKHR(queue, &p);
    static int shown;
    if (!shown) { shown = 1; sceSystemServiceHideSplashScreen(); }
}

/* what: a line of capitals; total 0: no bar. At most ten pictures a second, and always the last one of a step. */
void setup_screen_draw(const char *what, const char *note, unsigned done, unsigned total)
{
    if (!device) return;
    static struct timespec last; static const char *shown_what;
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    const double since = (now.tv_sec - last.tv_sec) + (now.tv_nsec - last.tv_nsec) / 1e9;
    if (what == shown_what && done != total && since < 0.1) return;
    last = now; shown_what = what;

    const int w = (int)extent.width, h = (int)extent.height, s = h / 360 > 0 ? h / 360 : 1;
    OverlayCanvas c = {(uint32_t *)mapped, w, h};
    overlay_fill(&c, 0, 0, w, h, 0x081040);
    overlay_centred(&c, w / 2, h / 4, "THE SIMS", s * 4, 0xFFFFFF);
    overlay_centred(&c, w / 2, h / 2 - 30 * s, what, s, 0xFFFFFF);
    if (total) {
        const int bw = w / 2, bh = 14 * s, x = (w - bw) / 2, y = h / 2 - 7 * s;
        overlay_fill(&c, x - 2 * s, y - 2 * s, bw + 4 * s, bh + 4 * s, 0x6070C0);
        overlay_fill(&c, x, y, bw, bh, 0x000018);
        overlay_fill(&c, x, y, (int)((long long)bw * done / total), bh, 0x40D040);
        char line[64];
        snprintf(line, sizeof line, "%u%%", (unsigned)((unsigned long long)done * 100 / total));
        overlay_centred(&c, w / 2, y + bh + 12 * s, line, s * 2, 0xFFE060);
        snprintf(line, sizeof line, "%u OF %u FILES", done, total);
        overlay_centred(&c, w / 2, y + bh + 36 * s, line, s, 0xC8C8FF);
    }
    if (note) overlay_centred(&c, w / 2, h * 4 / 5, note, s, 0xC8C8FF);
    present();
}

void setup_screen_close(void)
{
    if (device) {
        if (queue) vkQueueWaitIdle(queue);
        if (fence) vkDestroyFence(device, fence, NULL);
        if (pool) vkDestroyCommandPool(device, pool, NULL);
        if (buffer) vkDestroyBuffer(device, buffer, NULL);
        if (memory) vkFreeMemory(device, memory, NULL);
        if (swapchain) vkDestroySwapchainKHR(device, swapchain, NULL);
        vkDestroyDevice(device, NULL);
    }
    if (surface) vkDestroySurfaceKHR(instance, surface, NULL);
    if (instance) vkDestroyInstance(instance, NULL);
    device = VK_NULL_HANDLE; instance = VK_NULL_HANDLE; surface = VK_NULL_HANDLE; queue = VK_NULL_HANDLE;
    fence = VK_NULL_HANDLE; pool = VK_NULL_HANDLE; buffer = VK_NULL_HANDLE; memory = VK_NULL_HANDLE; swapchain = VK_NULL_HANDLE;
}
