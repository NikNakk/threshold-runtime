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

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "FAIL %s = %d\n", #x, r_); return 1; } } while (0)
enum { W = 2048, H = 1024, EYE = 1024 };

static uint32_t memory_type(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}

static int make_image(VkDevice d, VkPhysicalDevice pd, VkSampleCountFlagBits s, VkImageUsageFlags u,
                      VkImage *img, VkImageView *view) {
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = 1,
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
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(d, &vci, NULL, view));
    return 0;
}

struct marker { const char *name; int x, y, w, h; float r, g, b; };
static const struct marker markers[] = {
    {"left eye top-left",      96,  96,  96, 96, 1, 0, 0},
    {"left eye centre",       480, 480,  64, 64, 0, 0, 1},
    {"right eye centre",     1504, 480,  64, 64, 1, 1, 0},
    {"right eye bottom-right",1856, 832, 96, 96, 0, 1, 0},
    {"left eye bottom",       480, 900,  64, 64, 1, 0, 1},
};
#define NMARK (sizeof(markers) / sizeof(markers[0]))

int main(int argc, char **argv) {
    const int explicit_resolve = argc > 1 && !strcmp(argv[1], "explicit");
    // Zink's OpenGL resolve: draw without a resolve, then a pass that loads the target,
    // draws nothing and resolves.
    const int load_resolve = argc > 1 && (!strcmp(argv[1], "loadresolve") || !strcmp(argv[1], "midframe"));
    // The runtime's profile changes (gaze moved) after the eye target is drawn, and a pass
    // that clears the single-sample texture comes before the resolve, as Earth VR's does.
    const int midframe = argc > 1 && !strcmp(argv[1], "midframe");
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
    struct tf_image_profile profile = {sizeof(profile), 8, 2, 0, 123456789};
    for (unsigned v = 0; v < 2; v++) {
        profile.views[v] = (struct tf_image_profile_view){(int32_t)(v * EYE), 0, EYE, EYE};
        for (unsigned i = 0; i < 8; i++) {
            profile.views[v].horizontal[i] = (i == 3 || i == 4) ? 1.f : .25f;
            profile.views[v].vertical[i] = (i == 3 || i == 4) ? 1.f : .25f;
        }
    }
    if (tf_set_process_profile(&profile)) { fprintf(stderr, "FAIL publishing the profile\n"); return 1; }

    const VkImageUsageFlags u = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImage ms, single; VkImageView ms_view, single_view;
    if (make_image(device, pd, VK_SAMPLE_COUNT_4_BIT, u, &ms, &ms_view) ||
        make_image(device, pd, VK_SAMPLE_COUNT_1_BIT, u, &single, &single_view)) return 1;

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

    // The runtime ends frame 0; a new profile arrives mid-frame (no frame ended); then the
    // runtime ends a frame and the new profile may be taken.
    const int count_frames = !getenv("NO_FRAME_COUNT");
    for (int frame = 0; frame < 4; frame++) {
        if (frame == 1) {
            struct tf_image_profile moved = profile;
            moved.revision += 10;
            for (unsigned v = 0; v < 2; v++)
                for (unsigned i = 0; i < 8; i++) {
                    moved.views[v].horizontal[i] = (i == 5 || i == 6) ? 1.f : .25f;
                    moved.views[v].vertical[i] = (i == 1 || i == 2) ? 1.f : .25f;
                }
            tf_set_process_profile(&moved);
        }
        if (count_frames && frame != 1)
            printf("frame %d: runtime frame count %llu\n", frame, (unsigned long long)tf_end_process_frame());
        else
            printf("frame %d: no frame ended\n", frame);
        fflush(stdout);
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
        VkRenderingAttachmentInfo color = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = ms_view,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
            .resolveMode = load_resolve ? VK_RESOLVE_MODE_NONE : VK_RESOLVE_MODE_AVERAGE_BIT,
            .resolveImageView = load_resolve ? VK_NULL_HANDLE : single_view,
            .resolveImageLayout = VK_IMAGE_LAYOUT_GENERAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo rinfo = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}},
            .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color};
        vkCmdBeginRendering(cmd, &rinfo);
        for (unsigned i = 0; i < NMARK; i++) {
            VkClearAttachment ca = {VK_IMAGE_ASPECT_COLOR_BIT, 0,
                {.color = {.float32 = {markers[i].r, markers[i].g, markers[i].b, 1}}}};
            VkClearRect rect = {{{markers[i].x, markers[i].y}, {(uint32_t)markers[i].w, (uint32_t)markers[i].h}}, 0, 1};
            vkCmdClearAttachments(cmd, 1, &ca, 1, &rect);
        }
        vkCmdEndRendering(cmd);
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
    printf("red found in x %d..%d, y %d..%d (drawn at 96..191, 96..191)\n", x0, x1, y0, y1);
    printf("%s %s resolve\n", failures ? "FAILED" : "PASSED", load_resolve ? "load-and-resolve pass" : explicit_resolve ? "attachment + explicit" : "attachment");
    return failures ? 1 : 0;
}
