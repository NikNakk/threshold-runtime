// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
#include "bridge.h"
#include "frame_controller.h"
#include "space_trace.h"
#include "gles_metal.h"
// Android-only structs contain opaque pointers; no Android runtime is linked.
typedef void *jobject;
#define XR_USE_PLATFORM_ANDROID
#include <openxr/openxr_platform.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core_names.h"

// GLES is the guest-side bit; the host instance gets XR_KHR_metal_enable.
enum { VULKAN1 = 1, VULKAN2 = 2, GLES = 4, MAX_INSTANCES = 16 };
static const char *const vk_extensions[] = {
    "XR_KHR_vulkan_enable", "XR_KHR_vulkan_enable2"};
static PFN_xrGetInstanceProcAddr host_get_proc;
static PFN_xrEnumerateInstanceExtensionProperties host_enumerate;
static PFN_xrCreateInstance host_create;
static unsigned host_vulkan;
static uint32_t host_versions[2];
static int host_metal;
static const char *const foveation_extensions[] = {
    "XR_FB_swapchain_update_state", "XR_FB_foveation", "XR_FB_foveation_configuration",
    "XR_META_foveation_eye_tracked", "XR_MNDX_foveation_metal"};
static unsigned host_foveation;
static uint32_t host_foveation_version;
static int wants_angular_foveation(void) {
    const char *mode = getenv("QXR_FOVEATION");
    return mode && !strcmp(mode, "angular");
}
static int wants_fb_high(void) {
    const char *mode = getenv("QXR_FOVEATION");
    return mode && !strcmp(mode, "fb-high");
}
static int wants_foveation(void) {
    const char *v = getenv("QXR_GLES_FOVEATION");
    return v && !strcmp(v, "1");
}
static int host_image_layout;   // XR_FB_composition_layer_image_layout, for GLES flips
static pthread_mutex_t instances_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { XrInstance handle; unsigned vulkan; PFN_xrDestroyInstance destroy; } instances[MAX_INSTANCES];

// Direct core imports resolve against the most recent live instance. The
// generation changes whenever that instance does, invalidating trampoline caches.
static pthread_mutex_t direct_lock = PTHREAD_MUTEX_INITIALIZER;
static XrInstance direct_instance;
static unsigned direct_generation = 1;

static void set_direct_instance(XrInstance instance) {
    pthread_mutex_lock(&direct_lock);
    direct_instance = instance;
    direct_generation++;
    pthread_mutex_unlock(&direct_lock);
}

static int slot_for(XrInstance instance) {
    for (int i = 0; i < MAX_INSTANCES; i++)
        if (instances[i].handle == instance) return i;
    return -1;
}

int qxr_init(PFN_xrGetInstanceProcAddr host) {
    // Initialization is deliberately single-shot and happens before guest load.
    if (!host || host_get_proc) return -1;
    PFN_xrVoidFunction fn = NULL;
    if (XR_FAILED(host(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", &fn)) || !fn)
        return -1;
    host_enumerate = (PFN_xrEnumerateInstanceExtensionProperties)fn;
    fn = NULL;
    if (XR_FAILED(host(XR_NULL_HANDLE, "xrCreateInstance", &fn)) || !fn) return -1;
    host_create = (PFN_xrCreateInstance)fn;
    uint32_t count = 0;
    if (XR_FAILED(host_enumerate(NULL, 0, &count, NULL)) || count > 4096) return -1;
    XrExtensionProperties *props = calloc(count ? count : 1, sizeof(*props));
    if (!props) return -1;
    for (uint32_t i = 0; i < count; i++) props[i].type = XR_TYPE_EXTENSION_PROPERTIES;
    XrResult result = host_enumerate(NULL, count, &count, props);
    unsigned available = 0;
    if (XR_SUCCEEDED(result)) {
        for (uint32_t i = 0; i < count; i++)
            for (unsigned k = 0; k < 2; k++)
                if (!strcmp(props[i].extensionName, vk_extensions[k])) {
                    available |= 1u << k;
                    host_versions[k] = props[i].extensionVersion;
                }
        for (uint32_t i = 0; i < count; i++)
            if (!strcmp(props[i].extensionName, "XR_KHR_metal_enable")) host_metal = 1;
        for (uint32_t i = 0; i < count; i++)
            if (!strcmp(props[i].extensionName, "XR_FB_composition_layer_image_layout")) host_image_layout = 1;
    }
    if (XR_SUCCEEDED(result))
        for (uint32_t i = 0; i < count; i++)
            for (unsigned k = 0; k < sizeof foveation_extensions / sizeof *foveation_extensions; k++)
                if (!strcmp(props[i].extensionName, foveation_extensions[k])) {
                    if (k == 4) host_foveation_version = props[i].extensionVersion;
                    if (k != 4 || host_foveation_version >= 3) host_foveation |= 1u << k;
                }
    free(props);
    if (XR_FAILED(result)) return -1;
    host_vulkan = available;
    host_get_proc = host;
    qgm_init(host);
    return 0;
}

int qxr_open_loader(const char *path) {
    if (!path || path[0] != '/') {
        fprintf(stderr, "quest: supply an absolute host OpenXR loader path\n");
        return -1;
    }
    void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!library) { fprintf(stderr, "quest: %s\n", dlerror()); return -1; }
    PFN_xrGetInstanceProcAddr host = (PFN_xrGetInstanceProcAddr)dlsym(library, "xrGetInstanceProcAddr");
    if (!host || qxr_init(host)) { dlclose(library); return -1; }
    return 0; // Intentionally resident while returned function pointers exist.
}

static XrResult XRAPI_CALL enumerate(const char *layer, uint32_t capacity,
                                     uint32_t *count, XrExtensionProperties *out) {
    if (!count || (capacity && !out)) return XR_ERROR_VALIDATION_FAILURE;
    if (layer && *layer) return XR_ERROR_API_LAYER_NOT_PRESENT;
    // No optional vendor features or API layers are claimed in this milestone.
    const char *names[4] = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME};
    uint32_t versions[4] = {XR_KHR_android_create_instance_SPEC_VERSION};
    uint32_t total = 1;
    for (unsigned k = 0; k < 2; k++) if (host_vulkan & (1u << k)) {
        names[total] = vk_extensions[k]; versions[total++] = host_versions[k];
    }
    // Served by gles_metal.m through the host's Metal binding.
    if (host_metal) { names[total] = "XR_KHR_opengl_es_enable"; versions[total++] = 10; }
    *count = total;
    if (!capacity) return XR_SUCCESS;
    if (capacity < total) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < total; i++)
        if (out[i].type != XR_TYPE_EXTENSION_PROPERTIES || out[i].next)
            return XR_ERROR_VALIDATION_FAILURE;
    for (uint32_t i = 0; i < total; i++) {
        snprintf(out[i].extensionName, sizeof(out[i].extensionName), "%s", names[i]);
        out[i].extensionVersion = versions[i];
    }
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL layers(uint32_t capacity, uint32_t *count,
                                 XrApiLayerProperties *out) {
    (void)capacity; (void)out;
    if (!count) return XR_ERROR_VALIDATION_FAILURE;
    *count = 0;
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL initialize(const XrLoaderInitInfoBaseHeaderKHR *base) {
    if (!base || base->type != XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR || base->next)
        return XR_ERROR_VALIDATION_FAILURE;
    const XrLoaderInitInfoAndroidKHR *android = (const void *)base;
    return android->applicationVM && android->applicationContext ? XR_SUCCESS : XR_ERROR_VALIDATION_FAILURE;
}

static XrResult XRAPI_CALL create(const XrInstanceCreateInfo *info, XrInstance *instance) {
    if (!info || !instance) return XR_ERROR_VALIDATION_FAILURE;
    *instance = XR_NULL_HANDLE;
    if (info->type != XR_TYPE_INSTANCE_CREATE_INFO || info->createFlags ||
        (info->enabledExtensionCount && !info->enabledExtensionNames)) return XR_ERROR_VALIDATION_FAILURE;
    if (XR_VERSION_MAJOR(info->applicationInfo.apiVersion) != 1 ||
        XR_VERSION_MINOR(info->applicationInfo.apiVersion) != 0) return XR_ERROR_API_VERSION_UNSUPPORTED;
    if (info->enabledApiLayerCount) return XR_ERROR_API_LAYER_NOT_PRESENT;
    if (info->enabledExtensionCount > 4) return XR_ERROR_EXTENSION_NOT_PRESENT;
    const char *forwarded[12];
    uint32_t n = 0;
    unsigned enabled = 0;
    int wants_android = 0;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++) {
        const char *name = info->enabledExtensionNames[i];
        if (!name) return XR_ERROR_VALIDATION_FAILURE;
        for (uint32_t j = 0; j < i; j++)
            if (!strcmp(name, info->enabledExtensionNames[j])) return XR_ERROR_VALIDATION_FAILURE;
        if (!strcmp(name, XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME)) { wants_android = 1; continue; }
        if (!strcmp(name, "XR_KHR_opengl_es_enable")) {
            if (!host_metal) return XR_ERROR_EXTENSION_NOT_PRESENT;
            forwarded[n++] = "XR_KHR_metal_enable"; enabled |= GLES;
            continue;
        }
        unsigned bit = !strcmp(name, vk_extensions[0]) ? VULKAN1 :
                       !strcmp(name, vk_extensions[1]) ? VULKAN2 : 0;
        if (!(bit & host_vulkan)) return XR_ERROR_EXTENSION_NOT_PRESENT;
        forwarded[n++] = name; enabled |= bit;
    }
    const XrInstanceCreateInfoAndroidKHR *android = info->next;
    // For this first bounded adapter only the Android creation node is accepted.
    // Unknown/duplicate chains are refused rather than silently dropped.
    if (android && (!wants_android || android->type != XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR ||
                    android->next || !android->applicationVM || !android->applicationActivity))
        return XR_ERROR_VALIDATION_FAILURE;
    if (wants_android && !android) return XR_ERROR_VALIDATION_FAILURE;
    // GLES layers can then flip in the compositor instead of by a copy (gles_metal.m).
    int image_layout = (enabled & GLES) && host_image_layout;
    if (image_layout) forwarded[n++] = "XR_FB_composition_layer_image_layout";
    if (enabled && wants_angular_foveation() && host_foveation_version < 8) {
        fprintf(stderr, "quest: angular profiles require Monado Metal foveation version 8\n");
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    }
    if ((enabled && wants_angular_foveation()) || ((enabled & GLES) && wants_foveation())) {
        if (host_foveation != 31 || !host_metal || ((enabled & GLES) && !image_layout)) {
            fprintf(stderr, "gles-metal: foveation requires Monado Metal rate-map transport v3 and image layout\n");
            return XR_ERROR_EXTENSION_NOT_PRESENT;
        }
        if (!(enabled & GLES)) forwarded[n++] = "XR_KHR_metal_enable";
        for (unsigned k = 0; k < sizeof foveation_extensions / sizeof *foveation_extensions; k++)
            forwarded[n++] = foveation_extensions[k];
    }
    XrInstanceCreateInfo native = *info;
    native.next = NULL;
    native.enabledExtensionCount = n;
    native.enabledExtensionNames = n ? forwarded : NULL;
    pthread_mutex_lock(&instances_lock);
    int slot = slot_for(XR_NULL_HANDLE);
    XrResult result = slot < 0 ? XR_ERROR_LIMIT_REACHED : host_create(&native, instance);
    if (XR_SUCCEEDED(result)) {
        PFN_xrVoidFunction destroy_fn = NULL;
        result = host_get_proc(*instance, "xrDestroyInstance", &destroy_fn);
        if (XR_SUCCEEDED(result) && destroy_fn) {
            instances[slot].handle = *instance;
            instances[slot].vulkan = enabled;
            instances[slot].destroy = (PFN_xrDestroyInstance)destroy_fn;
            set_direct_instance(*instance);
            if (enabled & GLES) qgm_host_image_layout(image_layout);
        } else {
            // A host without the core destroy entry point is unusable. No
            // further objects can be created through this unregistered handle.
            *instance = XR_NULL_HANDLE;
            result = XR_ERROR_RUNTIME_FAILURE;
        }
    }
    pthread_mutex_unlock(&instances_lock);
    return result;
}

static XrResult XRAPI_CALL destroy(XrInstance instance) {
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    pthread_mutex_lock(&instances_lock);
    int slot = slot_for(instance);
    XrResult result = slot < 0 ? XR_ERROR_HANDLE_INVALID : instances[slot].destroy(instance);
    XrInstance next = XR_NULL_HANDLE;
    if (XR_SUCCEEDED(result)) {
        memset(&instances[slot], 0, sizeof(instances[slot]));
        qxr_frame_controller_forget(instance);
        for (int i = MAX_INSTANCES - 1; i >= 0 && !next; i--) next = instances[i].handle;
    }
    pthread_mutex_unlock(&instances_lock);
    if (XR_SUCCEEDED(result) && direct_instance == instance) set_direct_instance(next);
    return result;
}

static unsigned vulkan_function(const char *name) {
    const char *enable1[] = {"xrGetVulkanGraphicsRequirementsKHR", "xrGetVulkanInstanceExtensionsKHR",
                            "xrGetVulkanDeviceExtensionsKHR", "xrGetVulkanGraphicsDeviceKHR"};
    const char *enable2[] = {"xrGetVulkanGraphicsRequirements2KHR", "xrCreateVulkanInstanceKHR",
                            "xrCreateVulkanDeviceKHR", "xrGetVulkanGraphicsDevice2KHR"};
    for (unsigned i = 0; i < 4; i++) {
        if (!strcmp(name, enable1[i])) return VULKAN1;
        if (!strcmp(name, enable2[i])) return VULKAN2;
    }
    return 0;
}

XrResult XRAPI_CALL qxr_get_proc(XrInstance instance, const char *name, PFN_xrVoidFunction *out) {
    if (!out) return XR_ERROR_VALIDATION_FAILURE;
    *out = NULL;
    if (!name) return XR_ERROR_VALIDATION_FAILURE;
    if (!host_get_proc) return XR_ERROR_INITIALIZATION_FAILED;
    unsigned enabled = 0;
    if (instance) {
        pthread_mutex_lock(&instances_lock);
        int slot = slot_for(instance);
        if (slot >= 0) enabled = instances[slot].vulkan;
        pthread_mutex_unlock(&instances_lock);
        if (slot < 0) return XR_ERROR_HANDLE_INVALID;
    }
    #define LOCAL(n, f) if (!strcmp(name, n)) { *out = (PFN_xrVoidFunction)f; return XR_SUCCESS; }
    LOCAL("xrGetInstanceProcAddr", qxr_get_proc)
    LOCAL("xrEnumerateInstanceExtensionProperties", enumerate)
    LOCAL("xrEnumerateApiLayerProperties", layers)
    LOCAL("xrCreateInstance", create)
    LOCAL("xrInitializeLoaderKHR", initialize)
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    LOCAL("xrDestroyInstance", destroy)
    #undef LOCAL
    if ((enabled & GLES) || (enabled && (wants_angular_foveation() || wants_fb_high()))) {
        PFN_xrVoidFunction gles = qgm_proc(name);
        if (gles) { *out = gles; return XR_SUCCESS; }
    }
    for (unsigned i = 0; i < sizeof(qxr_core_names) / sizeof(qxr_core_names[0]); i++)
        if (!strcmp(name, qxr_core_names[i])) {
            XrResult result = host_get_proc(instance, name, out);
            if (XR_SUCCEEDED(result))
                *out = qxr_frame_controller_proc(host_get_proc, instance, name, qxr_trace_space_proc(name, *out));
            return result;
        }
    if (enabled & vulkan_function(name)) return host_get_proc(instance, name, out);
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

static PFN_xrVoidFunction qxr_direct_resolve(const char *name, PFN_xrVoidFunction *cache, unsigned *generation) {
    pthread_mutex_lock(&direct_lock);
    XrInstance instance = direct_instance;
    unsigned current = direct_generation;
    pthread_mutex_unlock(&direct_lock);
    if (*cache && *generation == current) return *cache;
    PFN_xrVoidFunction fn = NULL;
    if (!instance || XR_FAILED(qxr_get_proc(instance, name, &fn))) fn = NULL;
    *cache = fn;
    *generation = current;
    return fn;
}

#include "core_trampolines.h"

void *qxr_lookup(const char *name) {
    // The loader's export table, not a runtime extension dispatch shortcut.
    PFN_xrVoidFunction fn = NULL;
    if (!name) return NULL;
    if (!strcmp(name, "xrGetInstanceProcAddr") || !strcmp(name, "xrCreateInstance") ||
        !strcmp(name, "xrEnumerateInstanceExtensionProperties") ||
        !strcmp(name, "xrEnumerateApiLayerProperties") || !strcmp(name, "xrInitializeLoaderKHR"))
        return XR_SUCCEEDED(qxr_get_proc(XR_NULL_HANDLE, name, &fn)) ? (void *)fn : NULL;
    // Core commands imported directly from libopenxr_loader.so.
    for (unsigned i = 0; i < sizeof(qxr_direct_table) / sizeof(qxr_direct_table[0]); i++)
        if (!strcmp(name, qxr_direct_table[i].name)) return (void *)qxr_direct_table[i].fn;
    return NULL;
}
