// Checks that KosmicKrisp's implicit foveation takes a runtime profile published on an
// imported Metal texture (threshold-foveation API level 3). Run with
// MESA_KK_EXPERIMENTAL=fdm_rate KK_IMPLICIT_FDM=auto MESA_LOG_LEVEL=info.
#define VK_USE_PLATFORM_METAL_EXT
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_metal.h>
#import <Metal/Metal.h>
#include <threshold_foveation.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "FAIL %s = %d\n", #x, r_); return 1; } } while (0)

static uint32_t memory_type(VkPhysicalDevice pd, uint32_t bits) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return i;
    return 0;
}

int main(int argc, char **argv) {
    const int publish = !(argc > 1 && !strcmp(argv[1], "nopublish"));
    const int single = argc > 1 && !strcmp(argv[1], "single");
    const int process = argc > 1 && !strcmp(argv[1], "process");
    @autoreleasepool {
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
        const char *dext[] = {VK_EXT_METAL_OBJECTS_EXTENSION_NAME};
        VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f13, .queueCreateInfoCount = 1,
            .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = dext};
        VkDevice device;
        CHECK(vkCreateDevice(pd, &dci, NULL, &device));
        VkQueue queue;
        vkGetDeviceQueue(device, 0, 0, &queue);

        // The device's own MTLDevice, so the runtime image lives on it.
        PFN_vkExportMetalObjectsEXT export_objects =
            (PFN_vkExportMetalObjectsEXT)vkGetDeviceProcAddr(device, "vkExportMetalObjectsEXT");
        VkExportMetalDeviceInfoEXT mdev = {VK_STRUCTURE_TYPE_EXPORT_METAL_DEVICE_INFO_EXT};
        VkExportMetalObjectsInfoEXT objects = {VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECTS_INFO_EXT, &mdev};
        export_objects(device, &objects);
        id<MTLDevice> mtl = (id<MTLDevice>)mdev.mtlDevice;
        if (!mtl) { fprintf(stderr, "FAIL no MTLDevice\n"); return 1; }

        // A runtime swapchain image: two 1024x1024 eyes side by side, with a profile.
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                     width:2048 height:1024 mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> runtime_image = [mtl newTextureWithDescriptor:td];
        struct tf_image_profile profile = {sizeof(profile), 8, 2, 0, 123456789};
        for (unsigned v = 0; v < 2; v++) {
            profile.views[v] = (struct tf_image_profile_view){(int32_t)(v * 1024), 0, 1024, 1024};
            for (unsigned i = 0; i < 8; i++) {
                profile.views[v].horizontal[i] = (i == 3 || i == 4) ? 1.f : .25f;
                profile.views[v].vertical[i] = (i == 3 || i == 4) ? 1.f : .5f;
            }
        }
        if (process ? tf_set_process_profile(&profile) :
            publish && tf_metal_set_texture_profile((__bridge void *)runtime_image, &profile)) {
            fprintf(stderr, "FAIL publishing the profile\n"); return 1;
        }
        VkImportMetalTextureInfoEXT import = {VK_STRUCTURE_TYPE_IMPORT_METAL_TEXTURE_INFO_EXT, NULL,
            VK_IMAGE_ASPECT_PLANE_0_BIT, runtime_image};
        VkImageCreateInfo ri = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &import, .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {2048, 1024, 1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        VkImage imported;
        CHECK(vkCreateImage(device, &ri, NULL, &imported));

        // The application's own eye target: multisampled, one eye's size.
        VkImageCreateInfo ei = ri;
        ei.pNext = NULL;
        ei.extent = (VkExtent3D){1024, 1024, 1};
        ei.samples = single ? VK_SAMPLE_COUNT_1_BIT : VK_SAMPLE_COUNT_4_BIT;
        ei.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                   (single ? VK_IMAGE_USAGE_SAMPLED_BIT : 0);
        VkImage eye;
        CHECK(vkCreateImage(device, &ei, NULL, &eye));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, eye, &req);
        VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
            .memoryTypeIndex = memory_type(pd, req.memoryTypeBits)};
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(device, &mai, NULL, &memory));
        CHECK(vkBindImageMemory(device, eye, memory, 0));
        VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = eye,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkImageView view;
        CHECK(vkCreateImageView(device, &vci, NULL, &view));

        VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        VkCommandPool pool;
        CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
        VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        VkCommandBuffer cmd;
        CHECK(vkAllocateCommandBuffers(device, &cai, &cmd));
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkImageMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .image = eye,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &barrier};
        vkCmdPipelineBarrier2(cmd, &dep);
        // A pass that clears (does not load) the eye target: the start of its frame.
        VkRenderingAttachmentInfo color = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo rinfo = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {1024, 1024}},
            .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color};
        vkCmdBeginRendering(cmd, &rinfo);
        vkCmdEndRendering(cmd);
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
        CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(queue));
        puts("DONE one pass over an eye target with a runtime profile published");
        vkDestroyCommandPool(device, pool, NULL);
        vkDestroyImageView(device, view, NULL);
        vkDestroyImage(device, eye, NULL);
        vkFreeMemory(device, memory, NULL);
        vkDestroyImage(device, imported, NULL);
        vkDestroyDevice(device, NULL);
        vkDestroyInstance(instance, NULL);
    }
    return 0;
}
