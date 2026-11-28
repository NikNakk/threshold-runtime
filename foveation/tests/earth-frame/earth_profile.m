// Google Earth VR's frame shape under KosmicKrisp implicit foveation: a 4x multisampled
// two-eye target cleared, marked with vkCmdClearAttachments rectangles (rasterised, so
// foveated like draws), resolved by a resolve attachment into a single-sample texture and
// (mode "explicit") resolved again with vkCmdResolveImage. The single-sample texture is
// read back: each marker must sit where it was drawn.
// Run with MESA_KK_EXPERIMENTAL=custom_border,fdm_rate KK_IMPLICIT_FDM=auto.
#include <vulkan/vulkan.h>
#include <threshold_foveation.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "shaders.h"

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "FAIL %s = %d\n", #x, r_); return 1; } } while (0)
enum { W = 5600, H = 2856, EYE = 2800 };

static uint32_t memory_type(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}

static VkFormat g_fmt = VK_FORMAT_R8G8B8A8_UNORM;
static VkImageAspectFlags g_aspect = VK_IMAGE_ASPECT_COLOR_BIT;
static int make_image(VkDevice d, VkPhysicalDevice pd, VkSampleCountFlagBits s, VkImageUsageFlags u,
                      VkImage *img, VkImageView *view) {
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = g_fmt, .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = s, .usage = u};
    CHECK(vkCreateImage(d, &ci, NULL, img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(d, *img, &req);
    VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(pd, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    VkDeviceMemory m;
    CHECK(vkAllocateMemory(d, &mai, NULL, &m));
    CHECK(vkBindImageMemory(d, *img, m, 0));
    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = g_fmt,
        .subresourceRange = {g_aspect, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(d, &vci, NULL, view));
    return 0;
}

struct marker { const char *name; int x, y, w, h; float r, g, b; };
static const struct marker markers[] = {
    {"left eye top-left",      250,  250, 200, 200, 1, 0, 0},
    {"left eye centre",       1350, 1380, 100, 100, 0, 0, 1},
    {"right eye centre",      4150, 1380, 100, 100, 1, 1, 0},
    {"right eye bottom-right",5200, 2450, 200, 200, 0, 1, 0},
    {"left eye bottom",       1350, 2550, 100, 100, 1, 0, 1},
};
#define NMARK (sizeof(markers) / sizeof(markers[0]))

int main(int argc, char **argv) {
    // Markers are drawn as geometry; "flip" uses a negative-height viewport, as Zink does
    // for OpenGL's bottom-up framebuffers. The final image comes from an explicit resolve.
    const int flip_viewport = argc > 1 && !strcmp(argv[1], "flip");
    const int explicit_resolve = 1;
    // Zink's OpenGL resolve: draw without a resolve, then a pass that loads the target,
    // draws nothing and resolves.
    const int load_resolve = 0;
    // The runtime's profile changes (gaze moved) after the eye target is drawn, and a pass
    // that clears the single-sample texture comes before the resolve, as Earth VR's does.
    const int midframe = 0;
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    const char *iext[] = {VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
        .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR, .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = iext};
    VkInstance instance;
    CHECK(vkCreateInstance(&ici, NULL, &instance));
    uint32_t count = 1;
    VkPhysicalDevice pd;
    vkEnumeratePhysicalDevices(instance, &count, &pd);
    if (!count) { fprintf(stderr, "FAIL no device\n"); return 1; }
    float priority = 1;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
        .pQueuePriorities = &priority};
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = VK_TRUE, .synchronization2 = VK_TRUE};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f13, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci};
    VkDevice device;
    CHECK(vkCreateDevice(pd, &dci, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, 0, 0, &queue);

    // The runtime's process profile: two EYExEYE views side by side, full rate only in the
    // middle quarter of each axis.
    // Monado-like: 64 samples, a narrow full-rate core falling to 0.25 (PROFILE_CORE and
    // PROFILE_EDGE as fractions of the eye, around PROFILE_CX/CY).
    const float core = getenv("PROFILE_CORE") ? atof(getenv("PROFILE_CORE")) : 0.06f;
    const float edge = getenv("PROFILE_EDGE") ? atof(getenv("PROFILE_EDGE")) : 0.16f;
    const float cx = getenv("PROFILE_CX") ? atof(getenv("PROFILE_CX")) : 0.5f;
    const float cy = getenv("PROFILE_CY") ? atof(getenv("PROFILE_CY")) : 0.5f;
    const unsigned n = getenv("PROFILE_N") ? atoi(getenv("PROFILE_N")) : 64;
    struct tf_image_profile profile = {sizeof(profile), n, 2, 0, 123456789};
    for (unsigned v = 0; v < 2; v++) {
        profile.views[v] = (struct tf_image_profile_view){(int32_t)(v * EYE), 0, EYE, H};
        for (unsigned i = 0; i < n; i++) {
            float p = (i + 0.5f) / n;
            float dx = fabsf(p - cx), dy = fabsf(p - cy);
            float rx = dx <= core ? 1.f : dx >= edge ? .25f : 1.f - .75f * (dx - core) / (edge - core);
            float ry = dy <= core ? 1.f : dy >= edge ? .25f : 1.f - .75f * (dy - core) / (edge - core);
            profile.views[v].horizontal[i] = rx;
            profile.views[v].vertical[i] = ry;
        }
    }
    if (tf_set_process_profile(&profile)) { fprintf(stderr, "FAIL publishing the profile\n"); return 1; }

    const VkImageUsageFlags u = (getenv("EARTH_USAGE") ? (VkImageUsageFlags)strtoul(getenv("EARTH_USAGE"), NULL, 0) : 0) | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImage ms, single; VkImageView ms_view, single_view;
    if (make_image(device, pd, VK_SAMPLE_COUNT_4_BIT, u, &ms, &ms_view) ||
        make_image(device, pd, VK_SAMPLE_COUNT_1_BIT, u, &single, &single_view)) return 1;
    VkImage depth; VkImageView depth_view;
    g_fmt = VK_FORMAT_D32_SFLOAT_S8_UINT; g_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    if (make_image(device, pd, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                   &depth, &depth_view)) return 1;
    g_fmt = VK_FORMAT_R8G8B8A8_UNORM; g_aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    const VkAttachmentStoreOp depth_store = getenv("DEPTH_STORE") ? VK_ATTACHMENT_STORE_OP_STORE
                                                                  : VK_ATTACHMENT_STORE_OP_DONT_CARE;

    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)W * H * 4,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(device, &bci, NULL, &buffer));
    VkMemoryRequirements breq;
    vkGetBufferMemoryRequirements(device, buffer, &breq);
    VkMemoryAllocateInfo bmai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = breq.size,
        .memoryTypeIndex = memory_type(pd, breq.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory bmem;
    CHECK(vkAllocateMemory(device, &bmai, NULL, &bmem));
    CHECK(vkBindBufferMemory(device, buffer, bmem, 0));

    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(device, &cai, &cmd));

    VkShaderModuleCreateInfo vsi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vert_spv_len,
        .pCode = (const uint32_t *)vert_spv};
    VkShaderModuleCreateInfo fsi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = frag_spv_len,
        .pCode = (const uint32_t *)frag_spv};
    VkShaderModule vs, fs;
    CHECK(vkCreateShaderModule(device, &vsi, NULL, &vs));
    CHECK(vkCreateShaderModule(device, &fsi, NULL, &fs));
    VkPushConstantRange pcr = {VK_SHADER_STAGE_VERTEX_BIT, 0, 32};
    VkPipelineLayoutCreateInfo plci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(device, &plci, NULL, &layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms_state = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_4_BIT};
    VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba};
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo prci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt,
        .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT_S8_UINT, .stencilAttachmentFormat = VK_FORMAT_D32_SFLOAT_S8_UINT};
    VkPipelineDepthStencilStateCreateInfo dss = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_ALWAYS};
    VkGraphicsPipelineCreateInfo gpci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &prci,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms_state,
        .pColorBlendState = &cb, .pDynamicState = &ds, .pDepthStencilState = &dss, .layout = layout};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, NULL, &pipeline));

    // Two frames, as the profile is taken at a frame start.
    for (int frame = 0; frame < 3; frame++) {
        CHECK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkImageMemoryBarrier2 barriers[2] = {
            {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
             .image = ms, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
            {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
             .image = single, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
        };
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 2,
            .pImageMemoryBarriers = barriers};
        vkCmdPipelineBarrier2(cmd, &dep);
        VkImageMemoryBarrier2 dbar = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
             .image = depth, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1}};
        VkDependencyInfo ddep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &dbar};
        vkCmdPipelineBarrier2(cmd, &ddep);
        VkRenderingAttachmentInfo datt = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth_view,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = depth_store, .clearValue = {.depthStencil = {1, 0}}};
        VkRenderingAttachmentInfo color = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = ms_view,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
            .resolveMode = load_resolve ? VK_RESOLVE_MODE_NONE : VK_RESOLVE_MODE_AVERAGE_BIT,
            .resolveImageView = load_resolve ? VK_NULL_HANDLE : single_view,
            .resolveImageLayout = VK_IMAGE_LAYOUT_GENERAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo rinfo = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}},
            .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color,
            .pDepthAttachment = &datt, .pStencilAttachment = &datt};
        vkCmdBeginRendering(cmd, &rinfo);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        VkViewport viewport = flip_viewport ? (VkViewport){0, H, W, -(float)H, 0, 1}
                                            : (VkViewport){0, 0, W, H, 0, 1};
        VkRect2D scissor = {{0, 0}, {W, H}};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        for (unsigned i = 0; i < NMARK; i++) {
            const struct marker *m = &markers[i];
            float x0 = 2.f * m->x / W - 1, x1 = 2.f * (m->x + m->w) / W - 1;
            float y0 = 2.f * m->y / H - 1, y1 = 2.f * (m->y + m->h) / H - 1;
            if (flip_viewport) { float t = -y0; y0 = -y1; y1 = t; }
            float pc[8] = {x0, y0, x1, y1, m->r, m->g, m->b, 1};
            vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 32, pc);
            vkCmdDraw(cmd, 6, 1, 0, 0);
        }
        vkCmdEndRendering(cmd);
        if (getenv("STEP3")) {
            /* Earth's step 3: the eye target and depth again, loaded, a draw, no resolve. */
            VkRenderingAttachmentInfo c3 = color;
            c3.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; c3.resolveMode = VK_RESOLVE_MODE_NONE; c3.resolveImageView = VK_NULL_HANDLE;
            VkRenderingAttachmentInfo d3 = datt;
            d3.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            VkRenderingInfo r3 = rinfo;
            r3.pColorAttachments = &c3; r3.pDepthAttachment = &d3; r3.pStencilAttachment = &d3;
            vkCmdBeginRendering(cmd, &r3);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            const struct marker *m = &markers[1];
            float x0 = 2.f * m->x / W - 1, x1 = 2.f * (m->x + m->w) / W - 1;
            float y0 = 2.f * m->y / H - 1, y1 = 2.f * (m->y + m->h) / H - 1;
            if (flip_viewport) { float t = -y0; y0 = -y1; y1 = t; }
            float pc[8] = {x0, y0, x1, y1, m->r, m->g, m->b, 1};
            vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 32, pc);
            vkCmdDraw(cmd, 6, 1, 0, 0);
            vkCmdEndRendering(cmd);
        }
        VkMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
        VkDependencyInfo mdep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
        vkCmdPipelineBarrier2(cmd, &mdep);
        if (midframe) {
            CHECK(vkEndCommandBuffer(cmd));
            VkSubmitInfo s1 = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
            CHECK(vkQueueSubmit(queue, 1, &s1, VK_NULL_HANDLE));
            CHECK(vkQueueWaitIdle(queue));
            struct tf_image_profile moved = profile;
            moved.revision += 1000 + frame;
            for (unsigned v = 0; v < 2; v++)
                for (unsigned i = 0; i < 8; i++) {
                    moved.views[v].horizontal[i] = (i == 5 || i == 6) ? 1.f : .25f;
                    moved.views[v].vertical[i] = (i == 1 || i == 2) ? 1.f : .25f;
                }
            tf_set_process_profile(frame & 1 ? &profile : &moved);
            CHECK(vkResetCommandBuffer(cmd, 0));
            CHECK(vkBeginCommandBuffer(cmd, &bi));
            VkRenderingAttachmentInfo tc = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = single_view,
                .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
            VkRenderingInfo tri = rinfo;
            tri.pColorAttachments = &tc;
            vkCmdBeginRendering(cmd, &tri);
            vkCmdEndRendering(cmd);
            vkCmdPipelineBarrier2(cmd, &mdep);
        }
        if (load_resolve) {
            VkRenderingAttachmentInfo rc = color;
            rc.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            rc.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            rc.resolveImageView = single_view;
            VkRenderingInfo ri2 = rinfo;
            ri2.pColorAttachments = &rc;
            vkCmdBeginRendering(cmd, &ri2);
            vkCmdEndRendering(cmd);
            vkCmdPipelineBarrier2(cmd, &mdep);
        }
        if (explicit_resolve) {
            VkImageResolve region = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
                                     {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {W, H, 1}};
            vkCmdResolveImage(cmd, ms, VK_IMAGE_LAYOUT_GENERAL, single, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
            vkCmdPipelineBarrier2(cmd, &mdep);
        }
        VkBufferImageCopy copy = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {W, H, 1}};
        vkCmdCopyImageToBuffer(cmd, single, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &copy);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
        CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(queue));
    }

    unsigned char *px;
    CHECK(vkMapMemory(device, bmem, 0, VK_WHOLE_SIZE, 0, (void **)&px));
    int failures = 0;
    for (unsigned i = 0; i < NMARK; i++) {
        const int cx = markers[i].x + markers[i].w / 2, cy = markers[i].y + markers[i].h / 2;
        const unsigned char *p = px + ((size_t)cy * W + cx) * 4;
        const int ok = abs(p[0] - (int)(markers[i].r * 255)) < 40 && abs(p[1] - (int)(markers[i].g * 255)) < 40 &&
                       abs(p[2] - (int)(markers[i].b * 255)) < 40;
        failures += !ok;
        printf("%s %-24s at %4d,%4d: %3u %3u %3u\n", ok ? "ok  " : "FAIL", markers[i].name, cx, cy, p[0], p[1], p[2]);
    }
    // Where is red actually? Bounding box of red pixels.
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const unsigned char *p = px + ((size_t)y * W + x) * 4;
            if (p[0] > 200 && p[1] < 60 && p[2] < 60) {
                if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
            }
        }
    printf("red found in x %d..%d, y %d..%d (drawn at 250..449, 250..449)\n", x0, x1, y0, y1);
    printf("%s %s resolve\n", failures ? "FAILED" : "PASSED", flip_viewport ? "drawn, flipped viewport" : "drawn");
    return failures ? 1 : 0;
}
