// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
#include "bridge.h"
typedef void *jobject;
#define XR_USE_PLATFORM_ANDROID
#include <openxr/openxr_platform.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance, const char *, PFN_xrVoidFunction *);
extern int qxr_mock_fail_destroy;

int main(void) {
    assert(!qxr_init(xrGetInstanceProcAddr));
    // Direct core imports get trampolines; they fail cleanly with no live instance.
    PFN_xrWaitFrame direct_wait = (PFN_xrWaitFrame)qxr_lookup("xrWaitFrame");
    assert(direct_wait && direct_wait(XR_NULL_HANDLE, NULL, NULL) == XR_ERROR_FUNCTION_UNSUPPORTED);
    assert(!qxr_lookup("xrCreatePassthroughFB"));
    PFN_xrEnumerateInstanceExtensionProperties enumerate = qxr_lookup("xrEnumerateInstanceExtensionProperties");
    uint32_t count = 0;
    assert(enumerate(NULL, 0, &count, NULL) == XR_SUCCESS && count == 4);
    XrExtensionProperties props[4] = {{0}};
    for (int i = 0; i < 4; i++) props[i].type = XR_TYPE_EXTENSION_PROPERTIES;
    assert(enumerate(NULL, 1, &count, props) == XR_ERROR_SIZE_INSUFFICIENT);
    assert(enumerate("unknown-layer", 0, &count, NULL) == XR_ERROR_API_LAYER_NOT_PRESENT);
    assert(enumerate(NULL, 4, &count, props) == XR_SUCCESS);
    assert(props[1].extensionVersion == 10 && props[2].extensionVersion == 4);
    // The host's Metal binding is offered to guests as GLES, never by name.
    assert(!strcmp(props[3].extensionName, "XR_KHR_opengl_es_enable") && props[3].extensionVersion == 10);
    for (unsigned i = 0; i < count; i++)
        assert(strcmp(props[i].extensionName, "XR_FB_passthrough") && strcmp(props[i].extensionName, "XR_KHR_metal_enable"));
    PFN_xrCreateInstance create = qxr_lookup("xrCreateInstance");
    const char *extensions[] = {"XR_KHR_android_create_instance", "XR_KHR_vulkan_enable"};
    XrInstanceCreateInfo info = {0}; info.type = XR_TYPE_INSTANCE_CREATE_INFO;
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    info.enabledExtensionCount = 2; info.enabledExtensionNames = extensions;
    XrInstance instance;
    assert(create(&info, &instance) == XR_ERROR_VALIDATION_FAILURE); // missing Android node
    XrInstanceCreateInfoAndroidKHR android = {XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR, NULL, (void *)1, (void *)2};
    info.next = &android;
    android.applicationVM = NULL;
    assert(create(&info, &instance) == XR_ERROR_VALIDATION_FAILURE);
    android.applicationVM = (void *)1;
    android.next = &android;
    assert(create(&info, &instance) == XR_ERROR_VALIDATION_FAILURE); // cyclic chain
    android.next = NULL;
    extensions[1] = "XR_FB_passthrough";
    assert(create(&info, &instance) == XR_ERROR_EXTENSION_NOT_PRESENT);
    extensions[1] = "XR_KHR_vulkan_enable";
    extensions[1] = extensions[0];
    assert(create(&info, &instance) == XR_ERROR_VALIDATION_FAILURE);
    extensions[1] = "XR_KHR_vulkan_enable";
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 1, 0);
    assert(create(&info, &instance) == XR_ERROR_API_VERSION_UNSUPPORTED);
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    assert(create(&info, &instance) == XR_SUCCESS);
    PFN_xrVoidFunction fn = NULL;
    assert(qxr_get_proc(instance, "xrGetVulkanGraphicsRequirementsKHR", &fn) == XR_SUCCESS && fn);
    assert(qxr_get_proc(instance, "xrGetVulkanGraphicsRequirements2KHR", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED && !fn);
    assert(qxr_get_proc(instance, "xrCreatePassthroughFB", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED && !fn);
    assert(qxr_get_proc(instance, "xrGetOpenGLESGraphicsRequirementsKHR", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED && !fn);
    assert(qxr_get_proc(XR_NULL_HANDLE, "xrWaitFrame", &fn) == XR_ERROR_HANDLE_INVALID && !fn);
    assert(qxr_get_proc(instance, NULL, &fn) == XR_ERROR_VALIDATION_FAILURE && !fn);
    assert(qxr_get_proc(instance, "xrDestroyInstance", &fn) == XR_SUCCESS);
    PFN_xrDestroyInstance destroy = (PFN_xrDestroyInstance)fn;
    qxr_mock_fail_destroy = 1;
    assert(destroy(instance) == XR_ERROR_RUNTIME_FAILURE);
    assert(qxr_get_proc(instance, "xrWaitFrame", &fn) == XR_SUCCESS && fn);
    qxr_mock_fail_destroy = 0;
    assert(destroy(instance) == XR_SUCCESS);
    assert(qxr_get_proc(instance, "xrWaitFrame", &fn) == XR_ERROR_HANDLE_INVALID && !fn);

    // GLES reaches the host as XR_KHR_metal_enable (the mock refuses the GLES
    // name), and only a GLES instance gets the adapter's entry points.
    XrInstance gles;
    extensions[1] = "XR_KHR_opengl_es_enable";
    setenv("QXR_GLES_FOVEATION", "1", 1);
    assert(create(&info, &gles) == XR_ERROR_EXTENSION_NOT_PRESENT && !gles);
    unsetenv("QXR_GLES_FOVEATION");
    assert(create(&info, &gles) == XR_SUCCESS);
    assert(qxr_get_proc(gles, "xrGetOpenGLESGraphicsRequirementsKHR", &fn) == XR_SUCCESS && fn);
    assert(qxr_get_proc(gles, "xrGetVulkanGraphicsRequirementsKHR", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED && !fn);
    // The mock has no xrCreateSession, so only the adapter can answer this.
    assert(qxr_get_proc(gles, "xrCreateSession", &fn) == XR_SUCCESS && fn);
    assert(destroy(gles) == XR_SUCCESS);
    extensions[1] = "XR_KHR_vulkan_enable";

    // Separate live instances must not share their enabled-extension state.
    XrInstance first, second;
    assert(create(&info, &first) == XR_SUCCESS);
    extensions[1] = "XR_KHR_vulkan_enable2";
    assert(create(&info, &second) == XR_SUCCESS && second != first);
    assert(qxr_get_proc(first, "xrGetVulkanGraphicsRequirements2KHR", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED && !fn);
    assert(qxr_get_proc(second, "xrGetVulkanGraphicsRequirements2KHR", &fn) == XR_SUCCESS && fn);
    assert(qxr_get_proc(second, "xrGetVulkanGraphicsRequirementsKHR", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED && !fn);
    assert(destroy(first) == XR_SUCCESS);
    assert(destroy(second) == XR_SUCCESS);

    XrInstance handles[16];
    for (unsigned i = 0; i < 16; i++) assert(create(&info, &handles[i]) == XR_SUCCESS);
    assert(create(&info, &instance) == XR_ERROR_LIMIT_REACHED && !instance);
    for (unsigned i = 0; i < 16; i++) assert(destroy(handles[i]) == XR_SUCCESS);
    assert(create(&info, &instance) == XR_SUCCESS);
    assert(qxr_get_proc(instance, "xrDestroyInstance", &fn) == XR_SUCCESS);
    assert(((PFN_xrDestroyInstance)fn)(instance) == XR_SUCCESS);
    assert(qxr_get_proc(instance, "xrWaitFrame", &fn) == XR_ERROR_HANDLE_INVALID && !fn);
    puts("PASS: Android bootstrap, capability filtering, extension gating, instance retirement");
    return 0;
}
