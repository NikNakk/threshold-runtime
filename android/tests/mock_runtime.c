// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
#include "bridge.h"
#include <stdio.h>
#include <string.h>

// No device/session is opened. Deliberately exact sentinels make it impossible
// for a guest's synthetic clock/pose/swapchain to pass as host forwarding.
static int live[32];
int qxr_mock_fail_destroy;

static int instance_slot(XrInstance instance) {
    uintptr_t value = (uintptr_t)instance;
    if (value < 0x1234 || (value - 0x1234) % 16) return -1;
    unsigned slot = (unsigned)((value - 0x1234) / 16);
    return slot < 32 && live[slot] ? (int)slot : -1;
}
static XrResult XRAPI_CALL extensions(const char *layer, uint32_t capacity,
                                      uint32_t *count, XrExtensionProperties *out) {
    (void)layer;
    const char *names[] = {"XR_KHR_vulkan_enable", "XR_KHR_vulkan_enable2", "XR_FB_passthrough",
                           "XR_KHR_metal_enable"};
    *count = 4;
    if (!capacity) return XR_SUCCESS;
    if (capacity < 4) return XR_ERROR_SIZE_INSUFFICIENT;
    for (unsigned i = 0; i < 4; i++) {
        snprintf(out[i].extensionName, sizeof(out[i].extensionName), "%s", names[i]);
        out[i].extensionVersion = i == 0 ? 10 : 4;
    }
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL create(const XrInstanceCreateInfo *info, XrInstance *out) {
    if (info->next || info->enabledApiLayerCount) return XR_ERROR_VALIDATION_FAILURE;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++)
        if (strcmp(info->enabledExtensionNames[i], "XR_KHR_vulkan_enable") &&
            strcmp(info->enabledExtensionNames[i], "XR_KHR_vulkan_enable2") &&
            strcmp(info->enabledExtensionNames[i], "XR_KHR_metal_enable"))
            return XR_ERROR_EXTENSION_NOT_PRESENT;
    for (unsigned i = 0; i < 32; i++) if (!live[i]) {
        live[i] = 1;
        *out = (XrInstance)(uintptr_t)(0x1234 + 16 * i);
        return XR_SUCCESS;
    }
    return XR_ERROR_LIMIT_REACHED;
}
static XrResult XRAPI_CALL destroy(XrInstance instance) {
    int slot = instance_slot(instance);
    if (slot < 0) return XR_ERROR_HANDLE_INVALID;
    if (qxr_mock_fail_destroy) return XR_ERROR_RUNTIME_FAILURE;
    live[slot] = 0;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL system_get(XrInstance instance, const XrSystemGetInfo *info, XrSystemId *out) {
    if (instance_slot(instance) < 0 || info->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY)
        return XR_ERROR_VALIDATION_FAILURE;
    *out = 0x5678;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL wait_frame(XrSession session, const XrFrameWaitInfo *info, XrFrameState *out) {
    if (session != (XrSession)(uintptr_t)0x4321 || info->type != XR_TYPE_FRAME_WAIT_INFO)
        return XR_ERROR_HANDLE_INVALID;
    out->predictedDisplayTime = 9876543210123LL;
    out->predictedDisplayPeriod = 11111111;
    out->shouldRender = XR_FALSE;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL end_frame(XrSession session, const XrFrameEndInfo *info) {
    if (session != (XrSession)(uintptr_t)0x4321 || info->displayTime != 9876543210123LL ||
        info->layerCount != 1 || !info->layers || info->layers[0]->type != XR_TYPE_COMPOSITION_LAYER_QUAD)
        return XR_ERROR_VALIDATION_FAILURE;
    const XrCompositionLayerQuad *quad = (const void *)info->layers[0];
    return quad->subImage.swapchain == (XrSwapchain)(uintptr_t)0x9876 &&
           quad->space == (XrSpace)(uintptr_t)0x8765 && quad->subImage.imageArrayIndex == 1 &&
           quad->subImage.imageRect.offset.x == 7 ? XR_SUCCESS : XR_ERROR_VALIDATION_FAILURE;
}
static XrResult XRAPI_CALL vulkan_probe(void) { return XR_SUCCESS; }

XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *out) {
    (void)instance;
    *out = NULL;
    #define ENTRY(n, f) if (!strcmp(name, n)) { *out = (PFN_xrVoidFunction)f; return XR_SUCCESS; }
    ENTRY("xrGetInstanceProcAddr", xrGetInstanceProcAddr)
    ENTRY("xrEnumerateInstanceExtensionProperties", extensions)
    ENTRY("xrCreateInstance", create)
    ENTRY("xrDestroyInstance", destroy)
    ENTRY("xrGetSystem", system_get)
    ENTRY("xrWaitFrame", wait_frame)
    ENTRY("xrEndFrame", end_frame)
    ENTRY("xrGetVulkanGraphicsRequirementsKHR", vulkan_probe)
    ENTRY("xrGetVulkanGraphicsRequirements2KHR", vulkan_probe)
    #undef ENTRY
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}
