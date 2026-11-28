// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// One workload built both as Android ARM64 ELF and a native control executable.
// No Android sysroot is needed: only fixed-size Khronos types and shim imports.
#define VK_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#define XR_USE_GRAPHICS_API_VULKAN
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
typedef void *jobject;
#define XR_USE_PLATFORM_ANDROID
#include <openxr/openxr_platform.h>
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern char *getenv(const char *);
extern int printf(const char *, ...);
extern int strcmp(const char *, const char *);
extern int usleep(unsigned);
#ifdef QXR_INPUT_PROBE
#include "input_probe.h"
#endif

#define XR_FUNCTIONS(X) \
 X(DestroyInstance) X(GetInstanceProperties) X(GetSystem) X(GetVulkanGraphicsRequirements2KHR) \
 X(CreateVulkanInstanceKHR) X(GetVulkanGraphicsDevice2KHR) X(CreateVulkanDeviceKHR) \
 X(CreateSession) X(DestroySession) X(PollEvent) X(BeginSession) X(EndSession) X(RequestExitSession) \
 X(CreateReferenceSpace) X(DestroySpace) X(EnumerateViewConfigurationViews) \
 X(EnumerateSwapchainFormats) X(CreateSwapchain) X(DestroySwapchain) X(EnumerateSwapchainImages) \
 X(AcquireSwapchainImage) X(WaitSwapchainImage) X(ReleaseSwapchainImage) \
 X(WaitFrame) X(BeginFrame) X(EndFrame) X(LocateViews)
#define VK_INSTANCE_FUNCTIONS(X) \
 X(DestroyInstance) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceQueueFamilyProperties) \
 X(EnumerateDeviceExtensionProperties) X(GetDeviceProcAddr)
#define VK_DEVICE_FUNCTIONS(X) \
 X(DestroyDevice) X(GetDeviceQueue) X(CreateCommandPool) X(DestroyCommandPool) \
 X(AllocateCommandBuffers) X(ResetCommandPool) X(BeginCommandBuffer) X(EndCommandBuffer) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(QueueSubmit) X(DeviceWaitIdle) \
 X(CmdPipelineBarrier) X(CmdClearColorImage)
#define DECLARE_XR(n) static PFN_xr##n xr##n;
XR_FUNCTIONS(DECLARE_XR)
#define DECLARE_VK(n) static PFN_vk##n vk##n;
VK_INSTANCE_FUNCTIONS(DECLARE_VK)
VK_DEVICE_FUNCTIONS(DECLARE_VK)

// Diagnostics never treat positive OpenXR timeout/discard statuses as success.
#define XR_OK(call) do { XrResult result_ = (call); if (result_ != XR_SUCCESS) { \
    printf("quest-render: FAIL line=%d call=%s xr=%d\n", __LINE__, #call, result_); goto cleanup; } } while (0)
#define VK_OK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    printf("quest-render: FAIL line=%d call=%s vk=%d\n", __LINE__, #call, result_); goto cleanup; } } while (0)
#define REQUIRE(c) do { if (!(c)) { printf("quest-render: FAIL line=%d condition=%s\n", __LINE__, #c); goto cleanup; } } while (0)

struct chain {
    XrSwapchain handle;
    XrSwapchainImageVulkanKHR images[8];
    unsigned image_count;
    unsigned acquired[8];
};

int quest_fixture(void) {
    int status = 1;
    XrInstance instance = XR_NULL_HANDLE;
    XrSession session = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    VkInstance vi = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    struct chain chains[2] = {0};
    const char *separate_env = getenv("QXR_RENDER_SEPARATE");
    unsigned separate = separate_env && separate_env[0] == '1';
    const unsigned chain_count = separate ? 2 : 1;
    const unsigned array_size = separate ? 1 : 2;
    PFN_xrGetInstanceProcAddr get = NULL;
    PFN_vkGetInstanceProcAddr vg = NULL;
#ifdef QXR_NATIVE_CONTROL
    const char *xr_path = getenv("QXR_OPENXR_LOADER");
    const char *vk_path = getenv("QXR_VULKAN_LIBRARY");
    REQUIRE(xr_path && vk_path);
    void *xrl = dlopen(xr_path, 2);
    void *vkl = dlopen(vk_path, 2);
#else
    void *xrl = dlopen("libopenxr_loader.so", 2);
    void *vkl = dlopen("libvulkan.so", 2);
#endif
    REQUIRE(xrl && vkl);
    get = (PFN_xrGetInstanceProcAddr)dlsym(xrl, "xrGetInstanceProcAddr");
    vg = (PFN_vkGetInstanceProcAddr)dlsym(vkl, "vkGetInstanceProcAddr");
    REQUIRE(get && vg);
#ifndef QXR_NATIVE_CONTROL
    PFN_xrVoidFunction fn = NULL;
    XR_OK(get(XR_NULL_HANDLE, "xrInitializeLoaderKHR", &fn));
    XrLoaderInitInfoAndroidKHR init = {XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR, NULL, (void *)1, (void *)2};
    XR_OK(((PFN_xrInitializeLoaderKHR)fn)((const void *)&init));
#endif
    PFN_xrCreateInstance create;
    XR_OK(get(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction *)&create));
    XrInstanceCreateInfo ci = {.type = XR_TYPE_INSTANCE_CREATE_INFO,
        .applicationInfo = {.applicationName = "Quest ARM64 fixture", .engineName = "fixture",
                            .apiVersion = XR_MAKE_VERSION(1, 0, 0)}};
    const char *extensions[] = {"XR_KHR_vulkan_enable2", "XR_KHR_android_create_instance"};
    ci.enabledExtensionCount = 1;
    ci.enabledExtensionNames = extensions;
#ifndef QXR_NATIVE_CONTROL
    XrInstanceCreateInfoAndroidKHR android = {XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR, NULL, (void *)1, (void *)2};
    ci.next = &android;
    ci.enabledExtensionCount = 2;
#endif
    XR_OK(create(&ci, &instance));
#define GET_XR(n) XR_OK(get(instance, "xr" #n, (PFN_xrVoidFunction *)&xr##n)); REQUIRE(xr##n);
    XR_FUNCTIONS(GET_XR)
#undef GET_XR
    XrInstanceProperties properties = {.type = XR_TYPE_INSTANCE_PROPERTIES};
    XR_OK(xrGetInstanceProperties(instance, &properties));
    printf("quest-render: runtime=%s layout=%s\n", properties.runtimeName, separate ? "separate" : "array");
    XrSystemId system = 0;
    XrSystemGetInfo system_info = {.type = XR_TYPE_SYSTEM_GET_INFO, .formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XR_OK(xrGetSystem(instance, &system_info, &system));
    XrGraphicsRequirementsVulkan2KHR requirements = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    XR_OK(xrGetVulkanGraphicsRequirements2KHR(instance, system, &requirements));
    REQUIRE(requirements.minApiVersionSupported <= XR_MAKE_VERSION(1, 1, 0) &&
            requirements.maxApiVersionSupported >= XR_MAKE_VERSION(1, 1, 0));

    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Quest ARM64 fixture", .apiVersion = VK_API_VERSION_1_1};
    const char *portability[] = {"VK_KHR_portability_enumeration"};
    VkInstanceCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
        .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = portability};
    XrVulkanInstanceCreateInfoKHR xvi = {.type = XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR, .systemId = system,
        .pfnGetInstanceProcAddr = vg, .vulkanCreateInfo = &vci};
    VkResult vk_result = VK_ERROR_INITIALIZATION_FAILED;
    XR_OK(xrCreateVulkanInstanceKHR(instance, &xvi, &vi, &vk_result));
    REQUIRE(vk_result == VK_SUCCESS && vi);
#define GET_VI(n) vk##n = (PFN_vk##n)vg(vi, "vk" #n); REQUIRE(vk##n);
    VK_INSTANCE_FUNCTIONS(GET_VI)
#undef GET_VI
    XrVulkanGraphicsDeviceGetInfoKHR gpu_info = {.type = XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR, .systemId = system, .vulkanInstance = vi};
    XR_OK(xrGetVulkanGraphicsDevice2KHR(instance, &gpu_info, &physical));
    VkPhysicalDeviceProperties gpu_properties;
    vkGetPhysicalDeviceProperties(physical, &gpu_properties);
    printf("quest-render: gpu=%s\n", gpu_properties.deviceName);
    uint32_t queue_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &queue_count, NULL);
    REQUIRE(queue_count && queue_count <= 32);
    VkQueueFamilyProperties queues[32];
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &queue_count, queues);
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0; i < queue_count; i++) if (queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { family = i; break; }
    REQUIRE(family != UINT32_MAX);
    float priority = 1;
    VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = family,
        .queueCount = 1, .pQueuePriorities = &priority};
    const char *device_extensions[] = {"VK_KHR_portability_subset"};
    uint32_t extension_count = 0;
    VK_OK(vkEnumerateDeviceExtensionProperties(physical, NULL, &extension_count, NULL));
    REQUIRE(extension_count <= 512);
    VkExtensionProperties device_properties[512];
    VK_OK(vkEnumerateDeviceExtensionProperties(physical, NULL, &extension_count, device_properties));
    uint32_t enable_portability = 0;
    for (uint32_t i = 0; i < extension_count; i++)
        if (!strcmp(device_properties[i].extensionName, device_extensions[0])) enable_portability = 1;
    VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci, .enabledExtensionCount = enable_portability, .ppEnabledExtensionNames = device_extensions};
    XrVulkanDeviceCreateInfoKHR xdi = {.type = XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR, .systemId = system,
        .pfnGetInstanceProcAddr = vg, .vulkanPhysicalDevice = physical, .vulkanCreateInfo = &dci};
    XR_OK(xrCreateVulkanDeviceKHR(instance, &xdi, &device, &vk_result));
    REQUIRE(vk_result == VK_SUCCESS && device);
#define GET_VD(n) vk##n = (PFN_vk##n)vkGetDeviceProcAddr(device, "vk" #n); REQUIRE(vk##n);
    VK_DEVICE_FUNCTIONS(GET_VD)
#undef GET_VD
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    XrGraphicsBindingVulkanKHR binding = {.type = XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR,
        .instance = vi, .physicalDevice = physical, .device = device, .queueFamilyIndex = family};
    XrSessionCreateInfo sci = {.type = XR_TYPE_SESSION_CREATE_INFO, .next = &binding, .systemId = system};
    XR_OK(xrCreateSession(instance, &sci, &session));
#ifdef QXR_INPUT_PROBE
    REQUIRE(input_init(get, instance, session));
#endif
    XrReferenceSpaceCreateInfo rci = {.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO, .referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL,
        .poseInReferenceSpace.orientation.w = 1};
    XR_OK(xrCreateReferenceSpace(session, &rci, &space));
    XrViewConfigurationView views[2] = {{.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}, {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    uint32_t view_count = 0;
    XR_OK(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &view_count, views));
    REQUIRE(view_count == 2 && views[0].maxImageRectWidth >= 64 && views[1].maxImageRectWidth >= 64 &&
            views[0].maxImageRectHeight >= 64 && views[1].maxImageRectHeight >= 64);
    int64_t formats[64]; uint32_t format_count = 0;
    XR_OK(xrEnumerateSwapchainFormats(session, 64, &format_count, formats));
    int found = 0;
    for (unsigned i = 0; i < format_count; i++) found |= formats[i] == VK_FORMAT_R8G8B8A8_UNORM;
    REQUIRE(found);
    for (unsigned c = 0; c < chain_count; c++) {
        XrSwapchainCreateInfo swap = {.type = XR_TYPE_SWAPCHAIN_CREATE_INFO,
            .usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT,
            .format = VK_FORMAT_R8G8B8A8_UNORM, .sampleCount = 1, .width = 64, .height = 64,
            .faceCount = 1, .arraySize = array_size, .mipCount = 1};
        XR_OK(xrCreateSwapchain(session, &swap, &chains[c].handle));
        for (unsigned j = 0; j < 8; j++) chains[c].images[j].type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
        XR_OK(xrEnumerateSwapchainImages(chains[c].handle, 8, &chains[c].image_count, (void *)chains[c].images));
        REQUIRE(chains[c].image_count >= 2 && chains[c].image_count <= 8);
        printf("quest-render: chain=%u images=%u layers=%u\n", c, chains[c].image_count, array_size);
    }
    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family};
    VK_OK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    VkCommandBufferAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VK_OK(vkAllocateCommandBuffers(device, &allocate, &cmd));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    VK_OK(vkCreateFence(device, &fci, NULL, &fence));
    XrSessionState session_state = XR_SESSION_STATE_UNKNOWN;
    for (unsigned tries = 0; tries < 10000 && session_state != XR_SESSION_STATE_READY; tries++) {
        XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
        XrResult result = xrPollEvent(instance, &event);
        if (result == XR_SUCCESS && event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
            session_state = ((XrEventDataSessionStateChanged *)&event)->state;
        else REQUIRE(result == XR_SUCCESS || result == XR_EVENT_UNAVAILABLE);
        if (session_state != XR_SESSION_STATE_READY) usleep(1000);
    }
    REQUIRE(session_state == XR_SESSION_STATE_READY);
    XrSessionBeginInfo begin_session = {.type = XR_TYPE_SESSION_BEGIN_INFO, .primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
    XR_OK(xrBeginSession(session, &begin_session));
    unsigned rendered = 0;
    XrTime previous_time = 0;
    for (unsigned attempt = 0; attempt < 240 && rendered < 80; attempt++) {
        for (;;) {
            XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
            XrResult result = xrPollEvent(instance, &event);
            if (result == XR_EVENT_UNAVAILABLE) break;
            REQUIRE(result == XR_SUCCESS);
            if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                session_state = ((XrEventDataSessionStateChanged *)&event)->state;
                REQUIRE(session_state != XR_SESSION_STATE_STOPPING && session_state != XR_SESSION_STATE_EXITING && session_state != XR_SESSION_STATE_LOSS_PENDING);
            }
        }
        XrFrameWaitInfo wait = {.type = XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frame = {.type = XR_TYPE_FRAME_STATE};
        XR_OK(xrWaitFrame(session, &wait, &frame));
        REQUIRE(frame.predictedDisplayTime > previous_time && frame.predictedDisplayPeriod > 0);
        previous_time = frame.predictedDisplayTime;
        XrFrameBeginInfo begin = {.type = XR_TYPE_FRAME_BEGIN_INFO};
        XR_OK(xrBeginFrame(session, &begin));
        XrCompositionLayerProjectionView projection_views[2] = {{.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        XrCompositionLayerProjection projection = {.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION, .space = space, .viewCount = 2, .views = projection_views};
        const XrCompositionLayerBaseHeader *layer = (const void *)&projection;
        if (frame.shouldRender) {
            XrView located[2] = {{.type = XR_TYPE_VIEW}, {.type = XR_TYPE_VIEW}};
            XrViewLocateInfo locate = {.type = XR_TYPE_VIEW_LOCATE_INFO, .viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                .displayTime = frame.predictedDisplayTime, .space = space};
            XrViewState view_state = {.type = XR_TYPE_VIEW_STATE}; uint32_t located_count = 0;
            XR_OK(xrLocateViews(session, &locate, &view_state, 2, &located_count, located));
            REQUIRE(located_count == 2 && (view_state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT));
#ifdef QXR_INPUT_PROBE
            REQUIRE(input_tick(instance, session, space, frame.predictedDisplayTime));
#endif
            // Wait only for command-buffer reuse from the previous frame. There
            // is no application GPU completion wait between submit and release.
            VK_OK(vkWaitForFences(device, 1, &fence, VK_TRUE, 2000000000ULL));
            VK_OK(vkResetFences(device, 1, &fence));
            VK_OK(vkResetCommandPool(device, pool, 0));
            VkCommandBufferBeginInfo cb = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
            VK_OK(vkBeginCommandBuffer(cmd, &cb));
            uint32_t indices[2] = {0};
            for (unsigned c = 0; c < chain_count; c++) {
                XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                XR_OK(xrAcquireSwapchainImage(chains[c].handle, &acquire, &indices[c]));
                REQUIRE(indices[c] < chains[c].image_count);
                chains[c].acquired[indices[c]]++;
                XrSwapchainImageWaitInfo image_wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, .timeout = 2000000000LL};
                XR_OK(xrWaitSwapchainImage(chains[c].handle, &image_wait));
                for (unsigned slice = 0; slice < array_size; slice++) {
                    unsigned eye = separate ? c : slice;
                    unsigned phase = rendered / 20;
                    // Distinct eye pairs across all three primaries; phase 3
                    // repeats phase 0 after images have been recycled.
                    unsigned channel = eye == 0 ? (phase == 3 ? 0 : phase) : (phase == 3 ? 2 : (phase + 2) % 3);
                    VkClearColorValue color = {.float32 = {0, 0, 0, 1}};
                    color.float32[channel] = 1;
                    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                        .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        .image = chains[c].images[indices[c]].image,
                        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, slice, 1}};
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                        0, NULL, 0, NULL, 1, &barrier);
                    vkCmdClearColorImage(cmd, barrier.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &barrier.subresourceRange);
                    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
                    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                        0, NULL, 0, NULL, 1, &barrier);
                }
            }
            VK_OK(vkEndCommandBuffer(cmd));
            VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
            VK_OK(vkQueueSubmit(queue, 1, &submit, fence));
            for (unsigned c = 0; c < chain_count; c++) {
                XrSwapchainImageReleaseInfo release = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                XR_OK(xrReleaseSwapchainImage(chains[c].handle, &release));
            }
            for (unsigned eye = 0; eye < 2; eye++) {
                projection_views[eye].pose = located[eye].pose;
                projection_views[eye].fov = located[eye].fov;
                projection_views[eye].subImage.swapchain = chains[separate ? eye : 0].handle;
                projection_views[eye].subImage.imageArrayIndex = separate ? 0 : eye;
                projection_views[eye].subImage.imageRect.extent.width = 64;
                projection_views[eye].subImage.imageRect.extent.height = 64;
            }
            printf("quest-render: frame=%u phase=%u time=%lld period=%lld image0=%u image1=%u\n",
                rendered, rendered / 20, (long long)frame.predictedDisplayTime, (long long)frame.predictedDisplayPeriod, indices[0], indices[separate ? 1 : 0]);
            rendered++;
        }
        XrFrameEndInfo end = {.type = XR_TYPE_FRAME_END_INFO, .displayTime = frame.predictedDisplayTime,
            .environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE, .layerCount = frame.shouldRender ? 1u : 0u,
            .layers = frame.shouldRender ? &layer : NULL};
        XR_OK(xrEndFrame(session, &end));
    }
    REQUIRE(rendered == 80);
#ifdef QXR_INPUT_PROBE
    REQUIRE(input_finish());
#endif
    for (unsigned c = 0; c < chain_count; c++) {
        unsigned used = 0, repeated = 0;
        for (unsigned i = 0; i < chains[c].image_count; i++) { used += chains[c].acquired[i] != 0; repeated += chains[c].acquired[i] > 1; }
        REQUIRE(used >= 2 && repeated >= 2);
        printf("quest-render: reuse chain=%u used=%u repeated=%u\n", c, used, repeated);
    }
    // Cooperative session shutdown, including the runtime's STOPPING event.
    XR_OK(xrRequestExitSession(session));
    for (unsigned tries = 0; tries < 10000 && session_state != XR_SESSION_STATE_STOPPING; tries++) {
        XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
        XrResult result = xrPollEvent(instance, &event);
        REQUIRE(result == XR_SUCCESS || result == XR_EVENT_UNAVAILABLE);
        if (result == XR_SUCCESS && event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
            session_state = ((XrEventDataSessionStateChanged *)&event)->state;
        if (session_state != XR_SESSION_STATE_STOPPING) usleep(1000);
    }
    REQUIRE(session_state == XR_SESSION_STATE_STOPPING);
    XR_OK(xrEndSession(session));
    status = 0;
cleanup:
    // On failure the disposable fixture exits; destroy the session rather than
    // inventing a successful end-frame/end-session transition.
#define CLEAN_XR(call) do { XrResult result_ = (call); if (result_ != XR_SUCCESS) { \
    printf("quest-render: cleanup failed call=%s xr=%d\n", #call, result_); status = 1; } } while (0)
    if (device && vkDeviceWaitIdle && vkDeviceWaitIdle(device) != VK_SUCCESS) status = 1;
    if (device && fence && vkDestroyFence) vkDestroyFence(device, fence, NULL);
    if (device && pool && vkDestroyCommandPool) vkDestroyCommandPool(device, pool, NULL);
    for (unsigned c = 0; c < chain_count; c++) if (chains[c].handle && xrDestroySwapchain) CLEAN_XR(xrDestroySwapchain(chains[c].handle));
#ifdef QXR_INPUT_PROBE
    input_destroy_spaces();
#endif
    if (space && xrDestroySpace) CLEAN_XR(xrDestroySpace(space));
    if (session && xrDestroySession) CLEAN_XR(xrDestroySession(session));
#ifdef QXR_INPUT_PROBE
    if (input_set && input_DestroyActionSet) CLEAN_XR(input_DestroyActionSet(input_set));
#endif
    if (device && vkDestroyDevice) vkDestroyDevice(device, NULL);
    if (vi && vkDestroyInstance) vkDestroyInstance(vi, NULL);
    if (instance && xrDestroyInstance) CLEAN_XR(xrDestroyInstance(instance));
    printf("quest-render: %s\n", status ? "FAIL" : "PASS");
    return status;
}

#ifdef QXR_NATIVE_CONTROL
int main(void) { return quest_fixture(); }
#endif
