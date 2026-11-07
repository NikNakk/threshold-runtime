// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Compiled for Android ARM64; executed by Klepton in the host process.
#include <openxr/openxr.h>
typedef void *jobject;
#define XR_USE_PLATFORM_ANDROID
#include <openxr/openxr_platform.h>
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
// Wide formatters through Klepton + quest-host (Android wchar_t is 32-bit).
typedef __WCHAR_TYPE__ wchar_t;
extern int swprintf(wchar_t *, unsigned long, const wchar_t *, ...);
extern int vswprintf(wchar_t *, unsigned long, const wchar_t *, __builtin_va_list);
extern int swscanf(const wchar_t *, const wchar_t *, ...);
static int wide_equal(const wchar_t *a, const wchar_t *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
// A guest variadic function: its AAPCS64 va_list is what vswprintf receives.
static int guest_format(wchar_t *out, unsigned long n, const wchar_t *fmt, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int r = vswprintf(out, n, fmt, ap);
    __builtin_va_end(ap);
    return r;
}

// Android ELF constructor arrays can contain both -1 sentinels and null slots.
// Exercise real relocated constructors on both sides of those non-callable entries.
static int init_order;
static void init_first(void) { init_order = 1; }
static void init_second(void) { init_order = init_order == 1 ? 12 : -1; }
__attribute__((section(".init_array"), used))
static void (*const fixture_init[])(void) = {
    (void (*)(void))(uintptr_t)-1, init_first, 0,
    (void (*)(void))(uintptr_t)-1, init_second, 0
};

#define REQUIRE(c, code) do { if (!(c)) return code; } while (0)
int quest_fixture(void) {
    REQUIRE(init_order == 12, 22);
    void *loader = dlopen("libopenxr_loader.so", 2);
    REQUIRE(loader, 1);
    PFN_xrGetInstanceProcAddr get = (PFN_xrGetInstanceProcAddr)dlsym(loader, "xrGetInstanceProcAddr");
    REQUIRE(get, 2);
    // Direct core imports are quest-host trampolines (proved against the mock below).
    PFN_xrWaitFrame direct_wait = (PFN_xrWaitFrame)dlsym(loader, "xrWaitFrame");
    REQUIRE(direct_wait, 17);
    PFN_xrVoidFunction fn = 0;
    REQUIRE(get(XR_NULL_HANDLE, "xrInitializeLoaderKHR", &fn) == XR_SUCCESS, 3);
    XrLoaderInitInfoAndroidKHR init = {XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR, 0, (void *)1, (void *)2};
    REQUIRE(((PFN_xrInitializeLoaderKHR)fn)((const void *)&init) == XR_SUCCESS, 4);
    const char *extensions[] = {"XR_KHR_android_create_instance", "XR_KHR_vulkan_enable"};
    XrInstanceCreateInfoAndroidKHR android = {XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR, 0, (void *)1, (void *)2};
    XrInstanceCreateInfo info = {0};
    info.type = XR_TYPE_INSTANCE_CREATE_INFO;
    info.next = &android;
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    info.enabledExtensionCount = 2;
    info.enabledExtensionNames = extensions;
    XrInstance instance = XR_NULL_HANDLE;
    // A direct-import bootstrap and a dlopen/dlsym bootstrap share the adapter.
    REQUIRE(xrCreateInstance(&info, &instance) == XR_SUCCESS, 5);
    REQUIRE(get(instance, "xrGetSystem", &fn) == XR_SUCCESS, 6);
    XrSystemGetInfo system = {XR_TYPE_SYSTEM_GET_INFO, 0, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XrSystemId id = 0;
    REQUIRE(((PFN_xrGetSystem)fn)(instance, &system, &id) == XR_SUCCESS && id == 0x5678, 7);
    REQUIRE(get(instance, "xrWaitFrame", &fn) == XR_SUCCESS, 8);
    XrFrameWaitInfo wait = {XR_TYPE_FRAME_WAIT_INFO, 0};
    XrFrameState state = {0}; state.type = XR_TYPE_FRAME_STATE;
    REQUIRE(((PFN_xrWaitFrame)fn)((XrSession)(uintptr_t)0x4321, &wait, &state) == XR_SUCCESS, 9);
    REQUIRE(state.predictedDisplayTime == 9876543210123LL && state.predictedDisplayPeriod == 11111111 && !state.shouldRender, 10);
    // The direct import must reach the same host mock, with its exact sentinels.
    XrFrameState direct = {0}; direct.type = XR_TYPE_FRAME_STATE;
    REQUIRE(direct_wait((XrSession)(uintptr_t)0x4321, &wait, &direct) == XR_SUCCESS &&
            direct.predictedDisplayTime == 9876543210123LL && direct.predictedDisplayPeriod == 11111111, 18);
    REQUIRE(get(instance, "xrEndFrame", &fn) == XR_SUCCESS, 11);
    XrCompositionLayerQuad quad = {0};
    quad.type = XR_TYPE_COMPOSITION_LAYER_QUAD;
    quad.space = (XrSpace)(uintptr_t)0x8765;
    quad.subImage.swapchain = (XrSwapchain)(uintptr_t)0x9876;
    quad.subImage.imageArrayIndex = 1;
    quad.subImage.imageRect.offset.x = 7;
    const XrCompositionLayerBaseHeader *base = (const void *)&quad;
    XrFrameEndInfo end = {XR_TYPE_FRAME_END_INFO, 0, state.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 1, &base};
    REQUIRE(((PFN_xrEndFrame)fn)((XrSession)(uintptr_t)0x4321, &end) == XR_SUCCESS, 12);
    REQUIRE(get(instance, "xrCreatePassthroughFB", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED && !fn, 13);
    REQUIRE(get(instance, "xrDestroyInstance", &fn) == XR_SUCCESS, 14);
    REQUIRE(((PFN_xrDestroyInstance)fn)(instance) == XR_SUCCESS, 15);
    REQUIRE(get(instance, "xrGetSystem", &fn) == XR_ERROR_HANDLE_INVALID && !fn, 16);
    wchar_t text[32];
    REQUIRE(swprintf(text, 32, L"%d%%", 42) == 3 && wide_equal(text, L"42%"), 19);
    REQUIRE(guest_format(text, 32, L"%d%% %ls %.1f", 75, L"speed", 2.5) > 0 &&
            wide_equal(text, L"75% speed 2.5"), 20);
    int count = 0; float value = 0;
    REQUIRE(swscanf(L"17 2.5", L"%d %f", &count, &value) == 2 && count == 17 && value == 2.5f, 21);
    return 0;
}
