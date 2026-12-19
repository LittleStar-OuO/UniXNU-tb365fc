// First on-device probe for the NativeMali Vulkan/Metal stack.
//
// Loads the PanVK ICD dylib directly (no Vulkan loader needed), creates an
// instance and device through the libdrm-darwin shim, and exercises the BO
// path: allocate a buffer, map it, write a pattern and read it back.
// Results go to stdout/stderr and to /tmp/mali-vk-probe.log.

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>

#include <vulkan/vulkan.h>

#define PROBE_DYLIB "/private/var/ngpu/bin/libvulkan_panfrost.dylib"
#define PROBE_LOG "/private/var/ngpu/mali-vk-probe.log"

static FILE *g_log;
static FILE *g_console;

static void probe(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    fputs(line, stderr);
    if (g_log) {
        fputs(line, g_log);
        fflush(g_log);
    }
    if (g_console) {
        fputs(line, g_console);
        fflush(g_console);
    }
}

static void probe_open_logs(void)
{
    g_log = fopen(PROBE_LOG, "w");
    g_console = fopen("/dev/console", "w");
}

typedef PFN_vkVoidFunction (*PFN_icd_gipa)(VkInstance, const char *);

int main(void)
{
    probe_open_logs();
    probe("mali-vk-probe start\n");
    /* launchd starts the job early; give the accelerator service time to appear. */
    sleep(5);

    void *lib = dlopen(PROBE_DYLIB, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        probe("dlopen failed: %s\n", dlerror());
        return 11;
    }
    probe("dlopen ok\n");

    PFN_icd_gipa gipa = (PFN_icd_gipa)dlsym(lib, "vk_icdGetInstanceProcAddr");
    if (!gipa) {
        probe("vk_icdGetInstanceProcAddr missing\n");
        return 12;
    }
    /* diag780: put the draw-test verdict into the kernel's sheng log through the
       shim's own logger (it reaches the log buffer the host reads back). */
    void (*mali_log)(const char *, ...) =
        (void (*)(const char *, ...))dlsym(lib, "native_mali_log");
    if (mali_log)
        mali_log("probe: start native_mali_log ok");

    PFN_vkCreateInstance createInstance =
        (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    if (!createInstance) {
        probe("no vkCreateInstance\n");
        return 13;
    }

    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "mali-vk-probe",
        .applicationVersion = 1,
        .apiVersion = VK_API_VERSION_1_2,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkInstance instance = VK_NULL_HANDLE;
    VkResult res = createInstance(&ici, NULL, &instance);
    probe("vkCreateInstance=%d instance=%p\n", res, (void *)instance);
    if (res != VK_SUCCESS)
        return 14;

    PFN_vkEnumeratePhysicalDevices enumerate =
        (PFN_vkEnumeratePhysicalDevices)gipa(instance,
            "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties getProps =
        (PFN_vkGetPhysicalDeviceProperties)gipa(instance,
            "vkGetPhysicalDeviceProperties");
    PFN_vkGetPhysicalDeviceMemoryProperties getMemProps =
        (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(instance,
            "vkGetPhysicalDeviceMemoryProperties");
    PFN_vkCreateDevice createDevice =
        (PFN_vkCreateDevice)gipa(instance, "vkCreateDevice");
    PFN_vkGetDeviceProcAddr gdpa =
        (PFN_vkGetDeviceProcAddr)gipa(instance, "vkGetDeviceProcAddr");
    if (!enumerate || !getProps || !getMemProps || !createDevice || !gdpa) {
        probe("missing entrypoints\n");
        return 15;
    }

    uint32_t count = 0;
    res = enumerate(instance, &count, NULL);
    probe("vkEnumeratePhysicalDevices count=%u res=%d\n", count, res);
    if (res != VK_SUCCESS || !count)
        return 16;

    VkPhysicalDevice phys[4] = {};
    count = 4;
    res = enumerate(instance, &count, phys);
    probe("enumerate list res=%d count=%u\n", res, count);
    if (res != VK_SUCCESS || !count)
        return 17;

    VkPhysicalDeviceProperties props;
    getProps(phys[0], &props);
    probe("gpu=%s api=%u.%u.%u driver=0x%08x type=%u\n", props.deviceName,
        VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
        VK_VERSION_PATCH(props.apiVersion), props.driverVersion,
        props.deviceType);

    VkPhysicalDeviceMemoryProperties memProps;
    getMemProps(phys[0], &memProps);
    probe("memory types=%u heaps=%u\n", memProps.memoryTypeCount,
        memProps.memoryHeapCount);

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueCount = 1,
        .pQueuePriorities = &prio,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
    };
    VkDevice device = VK_NULL_HANDLE;
    res = createDevice(phys[0], &dci, NULL, &device);
    probe("vkCreateDevice=%d device=%p\n", res, (void *)device);
    if (res != VK_SUCCESS)
        return 18;

    PFN_vkCreateBuffer createBuffer =
        (PFN_vkCreateBuffer)gdpa(device, "vkCreateBuffer");
    PFN_vkDestroyBuffer destroyBuffer =
        (PFN_vkDestroyBuffer)gdpa(device, "vkDestroyBuffer");
    PFN_vkGetBufferMemoryRequirements getReqs =
        (PFN_vkGetBufferMemoryRequirements)gdpa(device,
            "vkGetBufferMemoryRequirements");
    PFN_vkAllocateMemory allocMemory =
        (PFN_vkAllocateMemory)gdpa(device, "vkAllocateMemory");
    PFN_vkFreeMemory freeMemory =
        (PFN_vkFreeMemory)gdpa(device, "vkFreeMemory");
    PFN_vkBindBufferMemory bindBuffer =
        (PFN_vkBindBufferMemory)gdpa(device, "vkBindBufferMemory");
    PFN_vkMapMemory mapMemory = (PFN_vkMapMemory)gdpa(device, "vkMapMemory");
    PFN_vkUnmapMemory unmapMemory =
        (PFN_vkUnmapMemory)gdpa(device, "vkUnmapMemory");
    if (!createBuffer || !getReqs || !allocMemory || !bindBuffer ||
        !mapMemory || !unmapMemory) {
        probe("missing device entrypoints\n");
        return 19;
    }

    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = 0x4000,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer buffer = VK_NULL_HANDLE;
    res = createBuffer(device, &bci, NULL, &buffer);
    probe("vkCreateBuffer=%d\n", res);
    if (res != VK_SUCCESS)
        return 20;

    VkMemoryRequirements reqs;
    getReqs(device, buffer, &reqs);
    probe("buffer reqs size=%llu align=%llu typeBits=0x%x\n",
        (unsigned long long)reqs.size, (unsigned long long)reqs.alignment,
        reqs.memoryTypeBits);

    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = reqs.size,
        .memoryTypeIndex = (uint32_t)__builtin_ctz(reqs.memoryTypeBits),
    };
    VkDeviceMemory memory = VK_NULL_HANDLE;
    res = allocMemory(device, &mai, NULL, &memory);
    probe("vkAllocateMemory=%d\n", res);
    if (res != VK_SUCCESS)
        return 21;

    res = bindBuffer(device, buffer, memory, 0);
    probe("vkBindBufferMemory=%d\n", res);
    if (res != VK_SUCCESS)
        return 22;

    void *map = NULL;
    res = mapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &map);
    probe("vkMapMemory=%d map=%p\n", res, map);
    if (res != VK_SUCCESS)
        return 23;

    uint32_t *words = (uint32_t *)map;
    for (uint32_t i = 0; i < 16; i++)
        words[i] = 0xa5a50000u | i;
    unmapMemory(device, memory);

    res = mapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &map);
    uint32_t mismatches = 0;
    if (res == VK_SUCCESS) {
        words = (uint32_t *)map;
        for (uint32_t i = 0; i < 16; i++) {
            if (words[i] != (0xa5a50000u | i))
                mismatches++;
        }
        unmapMemory(device, memory);
    }
    probe("readback mismatches=%u res=%d\n", mismatches, res);

    // diag780: the minimal v9 draw test - clear blue + red triangle into a
    // 64x64 RGBA8 image, copy to a host buffer and check the pixels.
    int gfxFailed = 1;
    unsigned gfxIn = 0, gfxOut = 0, gfxOth = 0;
    {
        static const uint32_t kVert[] = {
#include "tri_vert.inc"
        };
        static const uint32_t kFrag[] = {
#include "tri_frag.inc"
        };
        const uint32_t W = 64, H = 64;
        PFN_vkGetDeviceQueue getQueue = (PFN_vkGetDeviceQueue)gdpa(device, "vkGetDeviceQueue");
        PFN_vkCreateImage createImage = (PFN_vkCreateImage)gdpa(device, "vkCreateImage");
        PFN_vkGetImageMemoryRequirements getImgReqs = (PFN_vkGetImageMemoryRequirements)gdpa(device, "vkGetImageMemoryRequirements");
        PFN_vkBindImageMemory bindImage = (PFN_vkBindImageMemory)gdpa(device, "vkBindImageMemory");
        PFN_vkCreateImageView createView = (PFN_vkCreateImageView)gdpa(device, "vkCreateImageView");
        PFN_vkCreateRenderPass createRP = (PFN_vkCreateRenderPass)gdpa(device, "vkCreateRenderPass");
        PFN_vkCreateFramebuffer createFB = (PFN_vkCreateFramebuffer)gdpa(device, "vkCreateFramebuffer");
        PFN_vkCreateShaderModule createShader = (PFN_vkCreateShaderModule)gdpa(device, "vkCreateShaderModule");
        PFN_vkCreatePipelineLayout createPL = (PFN_vkCreatePipelineLayout)gdpa(device, "vkCreatePipelineLayout");
        PFN_vkCreateGraphicsPipelines createGP = (PFN_vkCreateGraphicsPipelines)gdpa(device, "vkCreateGraphicsPipelines");
        PFN_vkCreateCommandPool createPool = (PFN_vkCreateCommandPool)gdpa(device, "vkCreateCommandPool");
        PFN_vkAllocateCommandBuffers allocCB = (PFN_vkAllocateCommandBuffers)gdpa(device, "vkAllocateCommandBuffers");
        PFN_vkBeginCommandBuffer beginCB = (PFN_vkBeginCommandBuffer)gdpa(device, "vkBeginCommandBuffer");
        PFN_vkEndCommandBuffer endCB = (PFN_vkEndCommandBuffer)gdpa(device, "vkEndCommandBuffer");
        PFN_vkCmdPipelineBarrier barrier = (PFN_vkCmdPipelineBarrier)gdpa(device, "vkCmdPipelineBarrier");
        PFN_vkCmdBeginRenderPass beginRP = (PFN_vkCmdBeginRenderPass)gdpa(device, "vkCmdBeginRenderPass");
        PFN_vkCmdEndRenderPass endRP = (PFN_vkCmdEndRenderPass)gdpa(device, "vkCmdEndRenderPass");
        PFN_vkCmdBindPipeline bindPipe = (PFN_vkCmdBindPipeline)gdpa(device, "vkCmdBindPipeline");
        PFN_vkCmdSetViewport setVP = (PFN_vkCmdSetViewport)gdpa(device, "vkCmdSetViewport");
        PFN_vkCmdSetScissor setSC = (PFN_vkCmdSetScissor)gdpa(device, "vkCmdSetScissor");
        PFN_vkCmdDraw cmdDraw = (PFN_vkCmdDraw)gdpa(device, "vkCmdDraw");
        PFN_vkCmdCopyImageToBuffer copyImg = (PFN_vkCmdCopyImageToBuffer)gdpa(device, "vkCmdCopyImageToBuffer");
        PFN_vkCreateFence createFence = (PFN_vkCreateFence)gdpa(device, "vkCreateFence");
        PFN_vkQueueSubmit queueSubmit = (PFN_vkQueueSubmit)gdpa(device, "vkQueueSubmit");
        PFN_vkWaitForFences waitFences = (PFN_vkWaitForFences)gdpa(device, "vkWaitForFences");
        if (!getQueue || !createImage || !getImgReqs || !bindImage || !createView || !createRP ||
            !createFB || !createShader || !createPL || !createGP || !createPool || !allocCB ||
            !beginCB || !endCB || !barrier || !beginRP || !endRP || !bindPipe || !setVP ||
            !setSC || !cmdDraw || !copyImg || !createFence || !queueSubmit || !waitFences) {
            probe("gfx: missing entrypoints\n");
        } else {
            VkQueue queue = VK_NULL_HANDLE;
            getQueue(device, 0, 0, &queue);
            VkImageCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = 1,
                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
            VkImage image = VK_NULL_HANDLE;
            VkResult r = createImage(device, &ici, NULL, &image);
            probe("gfx: vkCreateImage=%d\n", r);
            if (r == VK_SUCCESS) {
                VkMemoryRequirements ireq;
                getImgReqs(device, image, &ireq);
                VkMemoryAllocateInfo imai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                    .allocationSize = ireq.size,
                    .memoryTypeIndex = (uint32_t)__builtin_ctz(ireq.memoryTypeBits)};
                VkDeviceMemory imem = VK_NULL_HANDLE;
                r = allocMemory(device, &imai, NULL, &imem);
                if (r == VK_SUCCESS)
                    r = bindImage(device, image, imem, 0);
                probe("gfx: image mem res=%d size=%llu\n", r, (unsigned long long)ireq.size);
            }
            if (r == VK_SUCCESS) {
                VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                    .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                    .format = VK_FORMAT_R8G8B8A8_UNORM,
                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
                VkImageView view = VK_NULL_HANDLE;
                r = createView(device, &vci, NULL, &view);
                probe("gfx: vkCreateImageView=%d\n", r);
                if (r == VK_SUCCESS) {
                    VkAttachmentDescription att = {0};
                    att.format = VK_FORMAT_R8G8B8A8_UNORM;
                    att.samples = VK_SAMPLE_COUNT_1_BIT;
                    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                    att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
                    VkSubpassDescription sub = {0};
                    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
                    sub.colorAttachmentCount = 1;
                    sub.pColorAttachments = &cref;
                    VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
                        .attachmentCount = 1, .pAttachments = &att,
                        .subpassCount = 1, .pSubpasses = &sub};
                    VkRenderPass rp = VK_NULL_HANDLE;
                    r = createRP(device, &rpci, NULL, &rp);
                    probe("gfx: vkCreateRenderPass=%d\n", r);
                    if (r == VK_SUCCESS) {
                        VkFramebufferCreateInfo fbci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                            .renderPass = rp, .attachmentCount = 1, .pAttachments = &view,
                            .width = W, .height = H, .layers = 1};
                        VkFramebuffer fb = VK_NULL_HANDLE;
                        r = createFB(device, &fbci, NULL, &fb);
                        if (r == VK_SUCCESS) {
                            VkShaderModuleCreateInfo vsi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                .codeSize = sizeof kVert, .pCode = kVert};
                            VkShaderModuleCreateInfo fsi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                .codeSize = sizeof kFrag, .pCode = kFrag};
                            VkShaderModule vmod = VK_NULL_HANDLE, fmod = VK_NULL_HANDLE;
                            r = createShader(device, &vsi, NULL, &vmod);
                            if (r == VK_SUCCESS)
                                r = createShader(device, &fsi, NULL, &fmod);
                            probe("gfx: shader modules res=%d\n", r);
                            if (r == VK_SUCCESS) {
                                VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                                VkPipelineLayout pl = VK_NULL_HANDLE;
                                r = createPL(device, &plci, NULL, &pl);
                                if (r == VK_SUCCESS) {
                                    VkPipelineShaderStageCreateInfo stages[2] = {
                                        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                         .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vmod, .pName = "main"},
                                        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                         .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fmod, .pName = "main"}};
                                    VkPipelineVertexInputStateCreateInfo vin = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
                                    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
                                    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                        .viewportCount = 1, .scissorCount = 1};
                                    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f};
                                    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
                                    VkPipelineColorBlendAttachmentState cba = {0};
                                    cba.colorWriteMask = 0xf;
                                    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                        .attachmentCount = 1, .pAttachments = &cba};
                                    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
                                    VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                        .dynamicStateCount = 2, .pDynamicStates = dyn};
                                    VkGraphicsPipelineCreateInfo gpci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                        .stageCount = 2, .pStages = stages, .pVertexInputState = &vin,
                                        .pInputAssemblyState = &ia, .pViewportState = &vp,
                                        .pRasterizationState = &rs, .pMultisampleState = &ms,
                                        .pColorBlendState = &cb, .pDynamicState = &ds,
                                        .layout = pl, .renderPass = rp, .subpass = 0};
                                    VkPipeline pipe = VK_NULL_HANDLE;
                                    r = createGP(device, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe);
                                    probe("gfx: vkCreateGraphicsPipelines=%d\n", r);
                                    if (r == VK_SUCCESS) {
                                        VkBufferCreateInfo bbci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                            .size = W * H * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
                                        VkBuffer rbuf = VK_NULL_HANDLE;
                                        r = createBuffer(device, &bbci, NULL, &rbuf);
                                        if (r == VK_SUCCESS) {
                                            VkMemoryRequirements breq;
                                            getReqs(device, rbuf, &breq);
                                            VkMemoryAllocateInfo bmai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                                .allocationSize = breq.size,
                                                .memoryTypeIndex = (uint32_t)__builtin_ctz(breq.memoryTypeBits)};
                                            VkDeviceMemory rmem = VK_NULL_HANDLE;
                                            r = allocMemory(device, &bmai, NULL, &rmem);
                                            if (r == VK_SUCCESS)
                                                r = bindBuffer(device, rbuf, rmem, 0);
                                            if (r == VK_SUCCESS) {
                                                VkCommandPoolCreateInfo cpci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                                    .queueFamilyIndex = 0};
                                                VkCommandPool pool = VK_NULL_HANDLE;
                                                r = createPool(device, &cpci, NULL, &pool);
                                                if (r == VK_SUCCESS) {
                                                    VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                        .commandBufferCount = 1};
                                                    VkCommandBuffer cmd = VK_NULL_HANDLE;
                                                    r = allocCB(device, &cbai, &cmd);
                                                    if (r == VK_SUCCESS) {
                                                        VkCommandBufferBeginInfo cbbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                                            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
                                                        r = beginCB(cmd, &cbbi);
                                                        if (r == VK_SUCCESS) {
                                                            VkImageMemoryBarrier b1 = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                                                .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                                                .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                                                .image = image,
                                                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
                                                            barrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                                                0, 0, NULL, 0, NULL, 1, &b1);
                                                            VkClearValue cv;
                                                            memset(&cv, 0, sizeof cv);
                                                            cv.color.float32[0] = 0.0f;
                                                            cv.color.float32[1] = 0.0f;
                                                            cv.color.float32[2] = 1.0f;
                                                            cv.color.float32[3] = 1.0f;
                                                            VkRenderPassBeginInfo rbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                                                                .renderPass = rp, .framebuffer = fb,
                                                                .renderArea = {{0, 0}, {W, H}},
                                                                .clearValueCount = 1, .pClearValues = &cv};
                                                            beginRP(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
                                                            VkViewport viewport = {0, 0, (float)W, (float)H, 0.0f, 1.0f};
                                                            VkRect2D scissor = {{0, 0}, {W, H}};
                                                            bindPipe(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                                                            setVP(cmd, 0, 1, &viewport);
                                                            setSC(cmd, 0, 1, &scissor);
                                                            cmdDraw(cmd, 3, 1, 0, 0);
                                                            endRP(cmd);
                                                            VkImageMemoryBarrier b2 = b1;
                                                            b2.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                                                            b2.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                                                            b2.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                                                            b2.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                                                            barrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                                                VK_PIPELINE_STAGE_TRANSFER_BIT,
                                                                0, 0, NULL, 0, NULL, 1, &b2);
                                                            VkBufferImageCopy region = {0};
                                                            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                                                            region.imageSubresource.layerCount = 1;
                                                            region.imageExtent.width = W;
                                                            region.imageExtent.height = H;
                                                            region.imageExtent.depth = 1;
                                                            copyImg(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                                rbuf, 1, &region);
                                                            VkMemoryBarrier hm = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                                                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                                                .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
                                                            barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                                                VK_PIPELINE_STAGE_HOST_BIT,
                                                                0, 1, &hm, 0, NULL, 0, NULL);
                                                            r = endCB(cmd);
                                                        }
                                                        if (r == VK_SUCCESS) {
                                                            VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
                                                            VkFence fence = VK_NULL_HANDLE;
                                                            r = createFence(device, &fci, NULL, &fence);
                                                            if (r == VK_SUCCESS) {
                                                                VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                                                    .commandBufferCount = 1, .pCommandBuffers = &cmd};
                                                                r = queueSubmit(queue, 1, &si, fence);
                                                                if (r == VK_SUCCESS) {
                                                                    r = waitFences(device, 1, &fence, VK_TRUE, 20000000000ull);
                                                                    probe("gfx: wait fence=%d\n", r);
                                                                }
                                                            }
                                                            if (r == VK_SUCCESS) {
                                                                void *rmap = NULL;
                                                                r = mapMemory(device, rmem, 0, VK_WHOLE_SIZE, 0, &rmap);
                                                                if (r == VK_SUCCESS) {
                                                                    const uint32_t *px = (const uint32_t *)rmap;
                                                                    unsigned in = 0, out = 0, oth = 0;
                                                                    for (uint32_t y = 0; y < H; y++)
                                                                        for (uint32_t x = 0; x < W; x++) {
                                                                            const uint32_t v = px[y * W + x];
                                                                            if (x + y == W - 1)
                                                                                continue;
                                                                            if (x + y < W - 1) {
                                                                                if (v == 0xff0000ffu) in++; else if (oth < 4) { probe("gfx: in (%u,%u)=%08x\n", x, y, v); oth++; }
                                                                            } else {
                                                                                if (v == 0xffff0000u) out++; else if (oth < 4) { probe("gfx: out (%u,%u)=%08x\n", x, y, v); oth++; }
                                                                            }
                                                                        }
                                                                    probe("gfx: triangle px in=%u out=%u other=%u\n", in, out, oth);
                                                                    gfxIn = in;
                                                                    gfxOut = out;
                                                                    gfxOth = oth;
                                                                    gfxFailed = !(oth == 0 && in > 0 && out > 0);
                                                                }
                                                                unmapMemory(device, rmem);
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        probe("gfx draw test %s\n", gfxFailed ? "FAIL" : "PASS");
        if (mali_log)
            mali_log("probe gfx: in=%u out=%u other=%u failed=%d", gfxIn, gfxOut, gfxOth, gfxFailed);
    }

    destroyBuffer(device, buffer, NULL);
    freeMemory(device, memory, NULL);
    int failed = res != VK_SUCCESS || mismatches != 0 || gfxFailed;
    probe("BO CPU readback %s (GPU submission not tested)\n", failed ? "FAIL" : "PASS");
    if (g_log)
        fclose(g_log);
    return failed ? 24 : 0;
}
