// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Guest XR_KHR_opengl_es_enable over host XR_KHR_metal_enable. See gles_metal.h.
//
// The guest's GLES is Klepton's ANGLE (Metal backend). Each runtime-owned
// MTLTexture slice is imported into that ANGLE with EGL_METAL_TEXTURE_ANGLE.
// Single-layer swapchains hand those imported textures to the guest directly.
// ANGLE can only import one slice of a 2D-array texture as a GL_TEXTURE_2D, so
// array swapchains give the guest an ANGLE-owned GL_TEXTURE_2D_ARRAY instead and
// copy its layers into the runtime slices at release.
//
// Ordering: Monado's Metal client commits an empty command buffer on the
// application queue at release and waits for it. ANGLE renders on its own
// queue, so at release ANGLE signals a shared event and the application queue
// encodes a wait for it first. No glFinish and no CPU wait are added here.
#include "gles_metal.h"
#include "monado_foveation.h"
#include <mach-o/dyld.h>
#include <math.h>
typedef void *jobject;
typedef void *EGLDisplay;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef unsigned EGLenum;
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#define XR_USE_GRAPHICS_API_METAL
#include <openxr/openxr_platform.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Klepton's ANGLE display device (kl_glfb.c). Initializes ANGLE when needed.
extern void *kl_glfb_mtl_device(void) __attribute__((weak_import));
// KL_GLFB_BACKEND=zink: Klepton runs Mesa Zink over KosmicKrisp instead of ANGLE.
// Runtime images are imported into GL by default. The copy fallback exports
// slice MTLTextures and Metal-blits them into the runtime images at release.
// See threshold-runtime docs/android/zink-gles-backend.md.
extern int kl_glfb_backend_is_zink(void) __attribute__((weak_import));
static int zink(void) { return kl_glfb_backend_is_zink && kl_glfb_backend_is_zink(); }
// Import the runtime images into Zink by default (QXR_ZINK_ZERO_COPY=0 opts out)
// (EGL_METAL_TEXTURE_ANGLE, which the kk-zink fork's EGL accepts), as on ANGLE.
// The guest still renders into its own texture and one GL blit flips it into the
// runtime image; that blit can go once the runtime offers
// XR_FB_composition_layer_image_layout's vertical flip.
static int zink_zero_copy(void) {
    static int on = -1;
    if (on < 0) { const char *v = getenv("QXR_ZINK_ZERO_COPY"); on = !v || !v[0] || v[0] == '1'; }
    return zink() && on;
}
// The opt-out Zink route: exported slices, then a Metal blit into the runtime image.
static int zink_exported(void) { return zink() && !zink_zero_copy(); }
// With zero-copy and the host's XR_FB_composition_layer_image_layout, a 2D
// swapchain needs no copy at all: the guest renders straight into the imported
// runtime image and its layers carry the vertical-flip bit (see end_frame).
static int host_flip;
void qgm_host_image_layout(int enabled) { host_flip = enabled; }
struct mesa_metal_texture { void *mtl_texture; uint32_t width, height, levels, samples; };

enum { MAX_SESSIONS = 8, MAX_CHAINS = 64, MAX_IMAGES = 8, MAX_LAYERS = 2 };

#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#define GL_TEXTURE_BINDING_2D 0x8069
#define GL_TEXTURE_BINDING_2D_ARRAY 0x8C1D
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_NEAREST 0x2600
#define GL_SCISSOR_TEST 0x0C11
#define GL_RASTERIZER_DISCARD 0x8C89
#define GL_COLOR_WRITEMASK 0x0C23
#define GL_RGBA8 0x8058
#define GL_SRGB8_ALPHA8 0x8C43
#define GL_RGBA16F 0x881A
#define EGL_NONE 0x3038
#define EGL_METAL_TEXTURE_ANGLE 0x34A7
#define EGL_METAL_TEXTURE_ARRAY_SLICE_ANGLE 0x34DD
#define EGL_SYNC_METAL_SHARED_EVENT_ANGLE 0x34D8
#define EGL_SYNC_METAL_SHARED_EVENT_OBJECT_ANGLE 0x34D9
#define EGL_SYNC_METAL_SHARED_EVENT_SIGNAL_VALUE_LO_ANGLE 0x34DA
#define EGL_SYNC_METAL_SHARED_EVENT_SIGNAL_VALUE_HI_ANGLE 0x34DB

// Colour formats only; the guest sees GL sized formats, Monado sees Metal ones.
static const struct { int64_t gl, mtl; } formats[] = {
    {GL_SRGB8_ALPHA8, MTLPixelFormatRGBA8Unorm_sRGB},
    {GL_RGBA8, MTLPixelFormatRGBA8Unorm},
    {GL_RGBA16F, MTLPixelFormatRGBA16Float},
};

static struct {
    void *(*GetCurrentDisplay)(void);
    void *(*GetCurrentContext)(void);
    void *(*CreateImageKHR)(void *, void *, unsigned, void *, const int32_t *);
    unsigned (*DestroyImageKHR)(void *, void *);
    void *(*CreateSync)(void *, unsigned, const intptr_t *);
    unsigned (*DestroySync)(void *, void *);
    void (*EGLImageTargetTexture2DOES)(unsigned, void *);
    void (*GenTextures)(int, uint32_t *);
    void (*DeleteTextures)(int, const uint32_t *);
    void (*BindTexture)(unsigned, uint32_t);
    void (*TexStorage2D)(unsigned, int, unsigned, int, int);
    void (*TexStorage3D)(unsigned, int, unsigned, int, int, int);
    void (*GenFramebuffers)(int, uint32_t *);
    void (*DeleteFramebuffers)(int, const uint32_t *);
    void (*BindFramebuffer)(unsigned, uint32_t);
    void (*FramebufferTexture2D)(unsigned, unsigned, unsigned, uint32_t, int);
    void (*FramebufferTextureLayer)(unsigned, unsigned, uint32_t, int, int);
    unsigned (*CheckFramebufferStatus)(unsigned);
    void (*BlitFramebuffer)(int, int, int, int, int, int, int, int, unsigned, unsigned);
    void (*GetIntegerv)(unsigned, int32_t *);
    void (*GetBooleanv)(unsigned, uint8_t *);
    uint8_t (*IsEnabled)(unsigned);
    void (*Enable)(unsigned);
    void (*Disable)(unsigned);
    void (*ColorMask)(uint8_t, uint8_t, uint8_t, uint8_t);
    void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *);
    void (*Flush)(void);
    unsigned (*GetError)(void);
    // Under Zink only (the ANGLE-only entries above may then be NULL).
    void (*Finish)(void);
    int (*ExportMetalTextureMESA)(void *, void *, unsigned, struct mesa_metal_texture *);
    int (*SignalMetalSharedEventMESA)(void *, void *, void *, uint64_t);
} gl;
static int gl_ready;

struct session {
    XrSession handle;
    int gles;
    id<MTLCommandQueue> queue;
    id<MTLSharedEvent> event;
    uint64_t value;
    void *last_sync;
    PFN_xrDestroySession destroy;
    PFN_xrEnumerateSwapchainFormats formats;
    PFN_xrCreateSwapchain create;
    PFN_xrDestroySwapchain destroy_chain;
    PFN_xrEnumerateSwapchainImages images;
    PFN_xrAcquireSwapchainImage acquire;
    PFN_xrReleaseSwapchainImage release;
    PFN_xrEndFrame end_frame;
    PFN_xrWaitSwapchainImage wait;
    PFN_xrCreateFoveationProfileFB create_profile;
    PFN_xrUpdateSwapchainFB update;
    qxr_get_foveation_metal_fn get_map;
    PFN_xrGetFoveationEyeTrackedStateMETA get_eye;
    XrFoveationProfileFB profile;
    int foveation;
    int angular;
    int (*set_texture_map)(void *, void *);
};

struct chain {
    XrSwapchain handle;
    struct session *session;
    int gles, enumerated;
    // copied: the guest renders into ANGLE-owned storage and each release
    // blits it into the runtime images (arrays, or GPU-private runtime images
    // that ANGLE cannot read back for glReadPixels).
    int copied;
    // direct: no copy; the guest's texture is the imported runtime image, stored
    // upside down for the compositor, so its layers are flagged to flip.
    int direct;
    uint32_t width, height, layers, count;
    unsigned gl_format;
    uint32_t guest[MAX_IMAGES];
    uint32_t slice[MAX_IMAGES][MAX_LAYERS];
    void *image[MAX_IMAGES][MAX_LAYERS];
    uint32_t fbo[2];
    uint32_t fifo[MAX_IMAGES];
    unsigned head, queued;
    unsigned releases;
    int view_known;
    uint32_t view_index;
    // Zink: each slice's exported MTLTexture, and the runtime image it is blitted to.
    id<MTLTexture> exported[MAX_IMAGES][MAX_LAYERS];
    id<MTLTexture> runtime[MAX_IMAGES];
};

static PFN_xrGetInstanceProcAddr host_get_proc;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct session sessions[MAX_SESSIONS];
static struct chain chains[MAX_CHAINS];
static int said_ordering;

void qgm_init(PFN_xrGetInstanceProcAddr host) { host_get_proc = host; }

static void say(const char *fmt, const char *detail) {
    printf("gles-metal: ");
    printf(fmt, detail);
    printf("\n");
    fflush(stdout);
}

// The same ANGLE image Klepton loaded: kl_glfb_mtl_device brings ANGLE up and
// RTLD_NOLOAD refuses any other copy of it.
static int load_gl(void) {
    if (gl_ready) return gl_ready > 0;
    gl_ready = -1;
    if (!kl_glfb_mtl_device || !kl_glfb_mtl_device()) {
        say("%s", zink() ? "Klepton's Zink backend has no Metal device (KL_ZINK_DIR, and a Mesa with eglExportMetalTextureMESA)"
                         : "Klepton ANGLE is not running (set KL_GLFB=1 and KL_ANGLE_DIR)");
        return 0;
    }
    const char *dir = getenv(zink() ? "KL_ZINK_DIR" : "KL_ANGLE_DIR");
    char path[1024];
    void *egl = NULL, *gles = NULL;
    if (zink()) {   // a Mesa build tree, or an install with both side by side
        snprintf(path, sizeof path, "%s/src/egl/libEGL.dylib", dir);
        if (!(egl = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD))) {
            snprintf(path, sizeof path, "%s/libEGL.dylib", dir);
            egl = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        }
        snprintf(path, sizeof path, "%s/src/mesa/glapi/es2api/libGLESv2.dylib", dir);
        if (!(gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD))) {
            snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir);
            gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        }
    } else {
    snprintf(path, sizeof path, "%s/libEGL.dylib", dir ? dir : "vendor/out/Debug");
    egl = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
    gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    }
    if (!egl || !gles) { say("%s", "Klepton's GLES libraries are not the loaded ones"); return 0; }
    void *(*get_proc)(const char *) = dlsym(egl, "eglGetProcAddress");
#define E(n) *(void **)&gl.n = dlsym(egl, "egl" #n)
#define G(n) *(void **)&gl.n = dlsym(gles, "gl" #n)
    E(GetCurrentDisplay); E(GetCurrentContext); E(CreateImageKHR); E(DestroyImageKHR);
    E(CreateSync); E(DestroySync);
    G(GenTextures); G(DeleteTextures); G(BindTexture); G(TexStorage2D); G(TexStorage3D); G(GenFramebuffers);
    G(DeleteFramebuffers); G(BindFramebuffer); G(FramebufferTexture2D); G(FramebufferTextureLayer);
    G(CheckFramebufferStatus); G(BlitFramebuffer); G(GetIntegerv); G(GetBooleanv); G(IsEnabled);
    G(Enable); G(Disable); G(ColorMask); G(ReadPixels); G(Flush); G(GetError); G(Finish);
#undef E
#undef G
    if (get_proc) *(void **)&gl.EGLImageTargetTexture2DOES = get_proc("glEGLImageTargetTexture2DOES");
    if (get_proc && !gl.CreateImageKHR) *(void **)&gl.CreateImageKHR = get_proc("eglCreateImageKHR");
    if (get_proc && !gl.DestroyImageKHR) *(void **)&gl.DestroyImageKHR = get_proc("eglDestroyImageKHR");
    if (get_proc && zink()) *(void **)&gl.ExportMetalTextureMESA = get_proc("eglExportMetalTextureMESA");
    if (get_proc && zink()) *(void **)&gl.SignalMetalSharedEventMESA = get_proc("eglSignalMetalSharedEventMESA");
    void **fn = (void **)&gl;
    void **angle_only[] = {(void **)&gl.CreateImageKHR, (void **)&gl.DestroyImageKHR, (void **)&gl.CreateSync,
                           (void **)&gl.DestroySync, (void **)&gl.EGLImageTargetTexture2DOES};
    for (size_t i = 0; i < sizeof gl / sizeof *fn; i++) {
        int optional = ((void **)&gl.ExportMetalTextureMESA == &fn[i] && !zink()) ||
                       (void **)&gl.SignalMetalSharedEventMESA == &fn[i];   // falls back to glFinish
        // Under Zink the sync entries are never used, and the image entries only by zero-copy.
        for (size_t k = 0; zink() && k < sizeof angle_only / sizeof *angle_only; k++)
            optional |= angle_only[k] == &fn[i] && (k == 2 || k == 3 || !zink_zero_copy());   // 2, 3: syncs
        if (!fn[i] && !optional) { say("%s", "the GLES library lacks a required EGL/GLES entry point"); return 0; }
    }
    gl_ready = 1;
    return 1;
}

// Lookups never match a null handle; free slots are found separately.
static struct session *find_session(XrSession handle) {
    for (int i = 0; handle && i < MAX_SESSIONS; i++)
        if (sessions[i].handle == handle) return &sessions[i];
    return NULL;
}

static struct session *free_session(void) {
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (!sessions[i].handle) return &sessions[i];
    return NULL;
}

static struct chain *find_chain(XrSwapchain handle) {
    for (int i = 0; handle && i < MAX_CHAINS; i++)
        if (chains[i].handle == handle) return &chains[i];
    return NULL;
}

static struct chain *free_chain(void) {
    for (int i = 0; i < MAX_CHAINS; i++)
        if (!chains[i].handle) return &chains[i];
    return NULL;
}

static unsigned mtl_to_gl(int64_t mtl) {
    for (size_t i = 0; i < sizeof formats / sizeof *formats; i++)
        if (formats[i].mtl == mtl) return (unsigned)formats[i].gl;
    return 0;
}

static int64_t gl_to_mtl(int64_t value) {
    for (size_t i = 0; i < sizeof formats / sizeof *formats; i++)
        if (formats[i].gl == value) return formats[i].mtl;
    return 0;
}

static XrResult host_proc(XrInstance instance, const char *name, void *out) {
    PFN_xrVoidFunction fn = NULL;
    XrResult result = host_get_proc(instance, name, &fn);
    if (XR_SUCCEEDED(result) && !fn) result = XR_ERROR_FUNCTION_UNSUPPORTED;
    *(PFN_xrVoidFunction *)out = fn;
    return result;
}

// The runtime's device must be ANGLE's: imported textures must live on it.
static XrResult runtime_device(XrInstance instance, XrSystemId system, id<MTLDevice> *out) {
    PFN_xrGetMetalGraphicsRequirementsKHR metal_requirements;
    XrResult result = host_proc(instance, "xrGetMetalGraphicsRequirementsKHR", &metal_requirements);
    if (XR_FAILED(result)) return result;
    XrGraphicsRequirementsMetalKHR metal = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_METAL_KHR};
    result = metal_requirements(instance, system, &metal);
    if (XR_FAILED(result)) return result;
    if (!load_gl()) return XR_ERROR_RUNTIME_FAILURE;
    id<MTLDevice> runtime = (id<MTLDevice>)metal.metalDevice;
    id<MTLDevice> angle = (id<MTLDevice>)kl_glfb_mtl_device();
    if (!runtime || runtime.registryID != angle.registryID) {
        say("%s", zink() ? "the runtime's Metal device is not KosmicKrisp's device"
                         : "the runtime's Metal device is not ANGLE's device");
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
    *out = angle;
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL requirements(XrInstance instance, XrSystemId system,
                                        XrGraphicsRequirementsOpenGLESKHR *out) {
    if (!out || out->type != XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR) return XR_ERROR_VALIDATION_FAILURE;
    id<MTLDevice> device = nil;
    XrResult result = runtime_device(instance, system, &device);
    if (XR_FAILED(result)) return result;
    // Klepton presents ANGLE as GLES 3.2 to guests.
    out->minApiVersionSupported = XR_MAKE_VERSION(3, 0, 0);
    out->maxApiVersionSupported = XR_MAKE_VERSION(3, 2, 0);
    return XR_SUCCESS;
}

static XrResult resolve_session_procs(XrInstance instance, struct session *s) {
    XrResult r;
    if (XR_FAILED(r = host_proc(instance, "xrDestroySession", &s->destroy)) ||
        XR_FAILED(r = host_proc(instance, "xrEnumerateSwapchainFormats", &s->formats)) ||
        XR_FAILED(r = host_proc(instance, "xrCreateSwapchain", &s->create)) ||
        XR_FAILED(r = host_proc(instance, "xrDestroySwapchain", &s->destroy_chain)) ||
        XR_FAILED(r = host_proc(instance, "xrEnumerateSwapchainImages", &s->images)) ||
        XR_FAILED(r = host_proc(instance, "xrAcquireSwapchainImage", &s->acquire)) ||
        XR_FAILED(r = host_proc(instance, "xrReleaseSwapchainImage", &s->release)) ||
        XR_FAILED(r = host_proc(instance, "xrEndFrame", &s->end_frame)))
        return r;
    return host_proc(instance, "xrWaitSwapchainImage", &s->wait);
}

static XrResult create_angular_profile(struct session *s, XrSession handle, int gles) {
    struct qxr_foveation_metal_layout layout = {
        .type = QXR_TYPE_FOVEATION_METAL_IMAGE_LAYOUT, .vertical_flip = XR_TRUE};
    struct qxr_foveation_angular_profile angular = {
        .type = QXR_TYPE_FOVEATION_ANGULAR_PROFILE, .next = gles ? &layout : NULL,
        .outer = .3f, .core = 12.f, .edge = 27.f, .step = 2.f, .tracked = XR_TRUE};
    const char *rates = getenv("QXR_FOVEATION_STRENGTH");
    char suffix;
    if (rates && sscanf(rates, "%f,%f,%f,%f%c", &angular.outer, &angular.core,
                        &angular.edge, &angular.step, &suffix) != 4)
        return XR_ERROR_VALIDATION_FAILURE;
    const char *centre = getenv("QXR_FOVEATION_CENTRE");
    if (centre && !strcmp(centre, "fixed")) angular.tracked = XR_FALSE;
    else if (centre && strcmp(centre, "tracked")) return XR_ERROR_VALIDATION_FAILURE;
    const char *falloff = getenv("QXR_FOVEATION_FALLOFF");
    struct qxr_foveation_angular_shape shape = {
        .type = QXR_TYPE_FOVEATION_ANGULAR_SHAPE, .next = angular.next, .sigma = 15.f};
    const char *sigma = getenv("QXR_FOVEATION_SIGMA");
    if (falloff && strcmp(falloff, "smoothstep")) {
        if (!strcmp(falloff, "gaussian-clamped")) shape.shape = 1;
        else if (!strcmp(falloff, "gaussian-floor")) shape.shape = 2;
        else if (!strcmp(falloff, "gaussian-core")) shape.shape = 3;
        else return XR_ERROR_VALIDATION_FAILURE;
        if (sigma) {
            char *end;
            shape.sigma = strtof(sigma, &end);
            if (end == sigma || *end || !isfinite(shape.sigma)) return XR_ERROR_VALIDATION_FAILURE;
        }
        angular.next = &shape;
    } else if (sigma) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    XrFoveationProfileCreateInfoFB info = {.type = XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB, .next = &angular};
    XrResult result = s->create_profile(handle, &info, &s->profile);
    if (XR_SUCCEEDED(result))
        fprintf(stderr, "quest: angular foveation %s %s %s, rates %g,%g,%g,%g, sigma %g\n",
                gles ? "GLES" : "Vulkan", angular.tracked ? "tracked" : "fixed", falloff ? falloff : "smoothstep",
                angular.outer, angular.core, angular.edge, angular.step, shape.sigma);
    return result;
}

static void *kk_proc(const char *symbol) {
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *name = _dyld_get_image_name(i);
        if (!strstr(name, "libvulkan_kosmickrisp")) continue;
        void *lib = dlopen(name, RTLD_NOW | RTLD_NOLOAD);
        if (!lib) continue;
        void *proc = dlsym(lib, symbol);
        dlclose(lib);
        if (proc) return proc;
    }
    return NULL;
}

static XrResult XRAPI_CALL create_session(XrInstance instance, const XrSessionCreateInfo *info, XrSession *out) {
    if (!info || !out || info->type != XR_TYPE_SESSION_CREATE_INFO) return XR_ERROR_VALIDATION_FAILURE;
    PFN_xrCreateSession create;
    XrResult result = host_proc(instance, "xrCreateSession", &create);
    if (XR_FAILED(result)) return result;
    const XrBaseInStructure *first = info->next;
    for (const XrBaseInStructure *n = first ? first->next : NULL; n; n = n->next)
        if (n->type == XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR) return XR_ERROR_VALIDATION_FAILURE;
    const XrGraphicsBindingOpenGLESAndroidKHR *gles =
        first && first->type == XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR ? (const void *)first : NULL;
    const char *mode = getenv("QXR_FOVEATION");
    if (!gles && mode && !strcmp(mode, "fb-high")) {
        fprintf(stderr, "quest: fb-high is a GLES comparison mode; use angular for Vulkan\n");
        return XR_ERROR_FEATURE_UNSUPPORTED;
    }
    // Unity's OpenXR plugin can bind a NULL EGLConfig. Nothing here uses the config (images are imported into the
    // current ANGLE context), so only the display and context are required.
    if (gles && !gles->config) say("%s", "xrCreateSession: binding has no EGLConfig; continuing without it");
    pthread_mutex_lock(&lock);
    struct session *s = free_session();
    if (!s) { pthread_mutex_unlock(&lock); return XR_ERROR_LIMIT_REACHED; }
    memset(s, 0, sizeof *s);
    result = resolve_session_procs(instance, s);
    XrSessionCreateInfo native = *info;
    XrGraphicsBindingMetalKHR metal = {.type = XR_TYPE_GRAPHICS_BINDING_METAL_KHR};
    if (XR_SUCCEEDED(result) && gles) {
        id<MTLDevice> device = nil;
        if (!gles->display || !gles->context) result = XR_ERROR_GRAPHICS_DEVICE_INVALID;
        if (XR_SUCCEEDED(result)) result = runtime_device(instance, info->systemId, &device);
        if (XR_SUCCEEDED(result)) {
            s->queue = [device newCommandQueue];
            s->event = [device newSharedEvent];
            if (!s->queue || !s->event) result = XR_ERROR_RUNTIME_FAILURE;
        }
        metal.next = gles->next;
        metal.commandQueue = (void *)s->queue;
        native.next = &metal;
    }
    const char *fov = getenv("QXR_GLES_FOVEATION");
    s->angular = mode && !strcmp(mode, "angular") &&
        (gles || (first && first->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR));
    if (XR_SUCCEEDED(result) && s->angular && !gles && !kk_proc("kk_implicit_fdm_set_profile")) {
        fprintf(stderr, "quest: Vulkan angular profiles require the implicit-foveation KosmicKrisp build\n");
        result = XR_ERROR_FEATURE_UNSUPPORTED;
    }
    if (XR_SUCCEEDED(result) && gles && (s->angular || (fov && !strcmp(fov, "1")))) {
        if (!zink_zero_copy() || !host_flip || !getenv("KK_METAL_FOVEATION") ||
            strcmp(getenv("KK_METAL_FOVEATION"), "1")) {
            say("%s", "foveation requires direct Zink and KK_METAL_FOVEATION=1");
            result = XR_ERROR_FEATURE_UNSUPPORTED;
        }
        if (XR_SUCCEEDED(result))
            *(void **)&s->set_texture_map = kk_proc("kk_metal_foveation_set_texture");
        if (XR_SUCCEEDED(result) && !s->set_texture_map) {
            say("%s", "KosmicKrisp lacks the Monado texture rate-map entry point");
            result = XR_ERROR_FEATURE_UNSUPPORTED;
        }
        if (XR_SUCCEEDED(result) && !s->angular)
            result = host_proc(instance, "xrGetFoveationMetalStateMNDX", &s->get_map);
        if (XR_SUCCEEDED(result) && !s->angular)
            result = host_proc(instance, "xrGetFoveationEyeTrackedStateMETA", &s->get_eye);
        if (XR_SUCCEEDED(result)) s->foveation = 1;
    }
    if (XR_SUCCEEDED(result) && (s->angular || s->foveation))
        result = host_proc(instance, "xrCreateFoveationProfileFB", &s->create_profile);
    if (XR_SUCCEEDED(result) && (s->angular || s->foveation))
        result = host_proc(instance, "xrUpdateSwapchainFB", &s->update);
    if (XR_SUCCEEDED(result)) result = create(instance, &native, out);
    if (XR_SUCCEEDED(result) && s->angular) {
        XrResult profile_result = create_angular_profile(s, *out, gles != NULL);
        if (XR_FAILED(profile_result)) {
            s->destroy(*out);
            *out = XR_NULL_HANDLE;
            result = profile_result;
        }
    }
    if (XR_SUCCEEDED(result)) {
        s->handle = *out;
        s->gles = gles != NULL;
        if (gles) say("%s", zink() ? "session uses XR_KHR_metal_enable on KosmicKrisp's MTLDevice (Zink)"
                                   : "session uses XR_KHR_metal_enable on ANGLE's MTLDevice");
    } else {
        [s->queue release];
        [s->event release];
        memset(s, 0, sizeof *s);
    }
    pthread_mutex_unlock(&lock);
    return result;
}

// Free the GL names and EGL images made for a chain; the chain record stays.
static void drop_images(struct chain *c, int delete_gl) {
    int any = 0;
    for (uint32_t i = 0; i < MAX_IMAGES; i++)
        for (uint32_t l = 0; l < MAX_LAYERS; l++) any |= c->slice[i][l] || c->image[i][l] != NULL;
    if (any && delete_gl) {
        void *display = gl.GetCurrentDisplay();
        for (uint32_t i = 0; i < MAX_IMAGES; i++) {
            for (uint32_t l = 0; l < MAX_LAYERS; l++) {
                if (c->slice[i][l]) gl.DeleteTextures(1, &c->slice[i][l]);
                if (c->image[i][l]) gl.DestroyImageKHR(display, c->image[i][l]);
            }
            if (c->copied && c->guest[i]) gl.DeleteTextures(1, &c->guest[i]);
        }
        if (c->fbo[0]) gl.DeleteFramebuffers(2, c->fbo);
    } else if (any) {
        say("%s", "swapchain images dropped without a current GL context; their GL names leak");
    }
    for (uint32_t i = 0; i < MAX_IMAGES; i++) {
        if (c->runtime[i] && c->session->set_texture_map)
            c->session->set_texture_map((void *)c->runtime[i], NULL);
        [c->runtime[i] release];   // exported textures are borrowed from Zink
        c->runtime[i] = nil;
        for (uint32_t l = 0; l < MAX_LAYERS; l++) c->exported[i][l] = nil;
    }
    memset(c->guest, 0, sizeof c->guest);
    memset(c->slice, 0, sizeof c->slice);
    memset(c->image, 0, sizeof c->image);
    memset(c->fbo, 0, sizeof c->fbo);
    c->enumerated = 0;
    c->copied = 0;
}

static void forget_chain(struct chain *c, int delete_gl) {
    if (c->gles) drop_images(c, delete_gl);
    memset(c, 0, sizeof *c);
}

static XrResult XRAPI_CALL destroy_session(XrSession handle) {
    pthread_mutex_lock(&lock);
    struct session *s = find_session(handle);
    if (!s) { pthread_mutex_unlock(&lock); return XR_ERROR_HANDLE_INVALID; }
    XrResult result = s->destroy(handle);
    if (XR_SUCCEEDED(result)) {
        // The runtime destroys remaining swapchains with the session.
        int current = gl_ready > 0 && gl.GetCurrentContext();
        for (int i = 0; i < MAX_CHAINS; i++)
            if (chains[i].session == s) forget_chain(&chains[i], current);
        if (s->last_sync && current) gl.DestroySync(gl.GetCurrentDisplay(), s->last_sync);
        [s->queue release];
        [s->event release];
        memset(s, 0, sizeof *s);
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static XrResult XRAPI_CALL enumerate_formats(XrSession handle, uint32_t capacity, uint32_t *count, int64_t *out) {
    pthread_mutex_lock(&lock);
    struct session *s = find_session(handle);
    PFN_xrEnumerateSwapchainFormats host = s ? s->formats : NULL;
    int gles = s && s->gles;
    pthread_mutex_unlock(&lock);
    if (!host) return XR_ERROR_HANDLE_INVALID;
    if (!gles) return host(handle, capacity, count, out);
    if (!count || (capacity && !out)) return XR_ERROR_VALIDATION_FAILURE;
    uint32_t n = 0;
    XrResult result = host(handle, 0, &n, NULL);
    if (XR_FAILED(result)) return result;
    int64_t native[64];
    if (n > 64) n = 64;
    if (n && XR_FAILED(result = host(handle, n, &n, native))) return result;
    uint32_t total = 0;
    int64_t mapped[64];
    for (uint32_t i = 0; i < n; i++)
        if (mtl_to_gl(native[i])) mapped[total++] = mtl_to_gl(native[i]);
    *count = total;
    if (!capacity) return XR_SUCCESS;
    if (capacity < total) return XR_ERROR_SIZE_INSUFFICIENT;
    memcpy(out, mapped, total * sizeof *out);
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL create_chain(XrSession handle, const XrSwapchainCreateInfo *info, XrSwapchain *out) {
    if (!info || !out || info->type != XR_TYPE_SWAPCHAIN_CREATE_INFO) return XR_ERROR_VALIDATION_FAILURE;
    pthread_mutex_lock(&lock);
    struct session *s = find_session(handle);
    struct chain *c = free_chain();
    XrResult result = !s ? XR_ERROR_HANDLE_INVALID : !c ? XR_ERROR_LIMIT_REACHED : XR_SUCCESS;
    XrSwapchainCreateInfo native = *info;
    if (XR_SUCCEEDED(result) && s->gles) {
        // Bounded MVP surface: plain colour images, at most two layers.
        // QXR_GLES_NO_ARRAY=1 declines array swapchains so guests fall back to
        // one 2D swapchain per eye (needed for MSAA via render-to-texture).
        const char *no_array = getenv("QXR_GLES_NO_ARRAY");
        if (info->next || info->createFlags || info->faceCount != 1 || info->mipCount != 1 ||
            info->sampleCount != 1 || !info->arraySize || info->arraySize > MAX_LAYERS ||
            (info->arraySize > 1 && no_array && no_array[0] == '1'))
            result = XR_ERROR_FEATURE_UNSUPPORTED;
        else if (!(native.format = gl_to_mtl(info->format)))
            result = XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
        native.usageFlags |= XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    }
    const int angular_colour = XR_SUCCEEDED(result) && s->angular &&
        (s->gles || (info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT));
    XrSwapchainCreateInfoFoveationFB foveation = {
        .type = XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB, .next = (void *)native.next};
    if (XR_SUCCEEDED(result) && (s->foveation || angular_colour)) {
        // Only full-image, separate eye swapchains are supported in this experiment.
        if (s->gles && info->arraySize != 1) result = XR_ERROR_FEATURE_UNSUPPORTED;
        else native.next = &foveation;
    }
    if (XR_SUCCEEDED(result)) result = s->create(handle, &native, out);
    if (XR_SUCCEEDED(result) && angular_colour) {
        XrSwapchainStateFoveationFB update = {.type = XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB, .profile = s->profile};
        XrResult profile_result = s->update(*out, (const XrSwapchainStateBaseHeaderFB *)&update);
        if (XR_FAILED(profile_result)) {
            s->destroy_chain(*out);
            *out = XR_NULL_HANDLE;
            result = profile_result;
        }
    }
    if (XR_SUCCEEDED(result)) {
        memset(c, 0, sizeof *c);
        c->handle = *out;
        c->session = s;
        c->gles = s->gles;
        c->width = info->width;
        c->height = info->height;
        c->layers = info->arraySize;
        c->gl_format = (unsigned)info->format;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static XrResult XRAPI_CALL destroy_chain(XrSwapchain handle) {
    pthread_mutex_lock(&lock);
    struct chain *c = find_chain(handle);
    if (!c) { pthread_mutex_unlock(&lock); return XR_ERROR_HANDLE_INVALID; }
    XrResult result = c->session->destroy_chain(handle);
    if (XR_SUCCEEDED(result)) forget_chain(c, gl_ready > 0 && gl.GetCurrentContext());
    pthread_mutex_unlock(&lock);
    return result;
}

static int saved_bind(unsigned query) {
    int32_t value = 0;
    gl.GetIntegerv(query, &value);
    return value;
}

// Import every runtime slice into the guest's current ANGLE context.
static XrResult build_images(struct chain *c, const XrSwapchainImageMetalKHR *metal) {
    void *display = gl.GetCurrentDisplay();
    if (!gl.GetCurrentContext() || !display) {
        say("%s", "xrEnumerateSwapchainImages needs the guest's GLES context current");
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    int gpu_private = 0;
    for (uint32_t i = 0; i < c->count; i++)
        gpu_private |= ((id<MTLTexture>)metal[i].texture).storageMode == MTLStorageModePrivate;
    const char *force = getenv("QXR_GLES_COPY");
    // QXR_GLES_COPY=1 always copies; =0 keeps zero-copy imports even when the
    // runtime images are GPU-private (guest readbacks of them then fail).
    c->copied = zink() || c->layers > 1 || (force && force[0] == '1') || (gpu_private && !(force && force[0] == '0'));
    // Zero-copy with a compositor flip: the guest gets the imported image itself.
    c->direct = zink_zero_copy() && host_flip && c->layers == 1;
    if (c->direct) c->copied = 0;
    int old2d = saved_bind(GL_TEXTURE_BINDING_2D), oldarray = saved_bind(GL_TEXTURE_BINDING_2D_ARRAY);
    while (gl.GetError()) {}
    XrResult result = XR_SUCCESS;
    for (uint32_t i = 0; i < c->count && XR_SUCCEEDED(result); i++) {
        c->runtime[i] = [(id<MTLTexture>)metal[i].texture retain];
        if (zink_exported()) {
            // One 2D slice per layer, owned by the bridge and sized and formatted
            // like the runtime image; each slice's MTLTexture is blitted into that
            // layer of the runtime image at release (the Metal export is 2D-only,
            // so array swapchains get a slice per layer rather than an array).
            for (uint32_t l = 0; l < c->layers && XR_SUCCEEDED(result); l++) {
                gl.GenTextures(1, &c->slice[i][l]);
                gl.BindTexture(GL_TEXTURE_2D, c->slice[i][l]);
                gl.TexStorage2D(GL_TEXTURE_2D, 1, c->gl_format, (int)c->width, (int)c->height);
                struct mesa_metal_texture m = {0};
                if (gl.GetError() || gl.ExportMetalTextureMESA(display, gl.GetCurrentContext(), c->slice[i][l], &m) ||
                    !m.mtl_texture) {
                    say("%s", "eglExportMetalTextureMESA failed for a swapchain slice");
                    result = XR_ERROR_RUNTIME_FAILURE;
                } else if ((c->exported[i][l] = (id<MTLTexture>)m.mtl_texture).pixelFormat != c->runtime[i].pixelFormat) {
                    say("%s", "exported slice and runtime image have different Metal pixel formats");
                    result = XR_ERROR_RUNTIME_FAILURE;
                }
            }
            if (XR_FAILED(result)) break;
        }
        for (uint32_t l = 0; !zink_exported() && l < c->layers && XR_SUCCEEDED(result); l++) {
            const int32_t attrs[] = {EGL_METAL_TEXTURE_ARRAY_SLICE_ANGLE, (int32_t)l, EGL_NONE};
            c->image[i][l] = gl.CreateImageKHR(display, NULL, EGL_METAL_TEXTURE_ANGLE, metal[i].texture, attrs);
            if (!c->image[i][l]) { say("%s", "eglCreateImageKHR(EGL_METAL_TEXTURE_ANGLE) failed"); result = XR_ERROR_RUNTIME_FAILURE; break; }
            gl.GenTextures(1, &c->slice[i][l]);
            gl.BindTexture(GL_TEXTURE_2D, c->slice[i][l]);
            gl.EGLImageTargetTexture2DOES(GL_TEXTURE_2D, c->image[i][l]);
            if (gl.GetError()) { say("%s", "glEGLImageTargetTexture2DOES failed"); result = XR_ERROR_RUNTIME_FAILURE; }
        }
        if (XR_FAILED(result)) break;
        if (!c->copied) { c->guest[i] = c->slice[i][0]; continue; }
        gl.GenTextures(1, &c->guest[i]);
        if (c->layers > 1) {
            gl.BindTexture(GL_TEXTURE_2D_ARRAY, c->guest[i]);
            gl.TexStorage3D(GL_TEXTURE_2D_ARRAY, 1, c->gl_format, (int)c->width, (int)c->height, (int)c->layers);
        } else {
            gl.BindTexture(GL_TEXTURE_2D, c->guest[i]);
            gl.TexStorage2D(GL_TEXTURE_2D, 1, c->gl_format, (int)c->width, (int)c->height);
        }
        if (gl.GetError()) { say("%s", "guest texture storage failed"); result = XR_ERROR_RUNTIME_FAILURE; }
    }
    if (XR_SUCCEEDED(result) && (c->copied || c->direct)) gl.GenFramebuffers(2, c->fbo);   // direct: for the dump
    if (getenv("QXR_GLES_NAMES"))
        for (uint32_t i = 0; i < c->count; i++)
            printf("gles-metal: chain %td image %u guest texture %u (ctx %p, thread %p)\n", c - chains, i, c->guest[i],
                   gl.GetCurrentContext(), (void *)pthread_self());
    gl.BindTexture(GL_TEXTURE_2D, (uint32_t)old2d);
    gl.BindTexture(GL_TEXTURE_2D_ARRAY, (uint32_t)oldarray);
    if (XR_SUCCEEDED(result) && c->direct)
        say("%s", "Zink direct swapchain: the guest renders into the imported runtime image; its layers flip "
                  "in the compositor (XR_FB_composition_layer_image_layout)");
    else if (XR_SUCCEEDED(result) && zink_zero_copy())
        say("%s", "Zink zero-copy swapchain: runtime images imported; guest texture -> GL blit (flip) into them "
                  "per release");
    else if (XR_SUCCEEDED(result) && c->layers > 1 && zink())
        say("%s", "Zink array swapchain: guest GL_TEXTURE_2D_ARRAY -> GL blit (flip) per layer -> exported slices -> "
                  "Metal blit into each runtime layer, per release");
    else if (XR_SUCCEEDED(result) && c->layers > 1)
        say("%s", "array swapchain: guest GL_TEXTURE_2D_ARRAY, one GPU layer copy per release");
    else if (XR_SUCCEEDED(result) && zink())
        say("%s", "Zink swapchain: guest texture -> GL blit (flip) -> exported slice -> Metal blit into the "
                  "runtime image, per release");
    else if (XR_SUCCEEDED(result) && c->copied)
        say("%s", "copied swapchain: runtime images are GPU-private, so the guest gets readable storage "
                  "and one GPU copy per release");
    return result;
}

static XrResult XRAPI_CALL enumerate_images(XrSwapchain handle, uint32_t capacity, uint32_t *count,
                                            XrSwapchainImageBaseHeader *out) {
    pthread_mutex_lock(&lock);
    struct chain *c = find_chain(handle);
    if (!c) { pthread_mutex_unlock(&lock); return XR_ERROR_HANDLE_INVALID; }
    PFN_xrEnumerateSwapchainImages host = c->session->images;
    XrResult result = XR_SUCCESS;
    if (!c->gles) { pthread_mutex_unlock(&lock); return host(handle, capacity, count, out); }
    if (!count || (capacity && !out)) result = XR_ERROR_VALIDATION_FAILURE;
    uint32_t n = 0;
    if (XR_SUCCEEDED(result)) result = host(handle, 0, &n, NULL);
    if (XR_SUCCEEDED(result) && (!n || n > MAX_IMAGES)) result = XR_ERROR_RUNTIME_FAILURE;
    if (XR_SUCCEEDED(result)) *count = n;
    if (XR_SUCCEEDED(result) && capacity) {
        XrSwapchainImageOpenGLESKHR *images = (XrSwapchainImageOpenGLESKHR *)out;
        if (capacity < n) result = XR_ERROR_SIZE_INSUFFICIENT;
        for (uint32_t i = 0; i < n && XR_SUCCEEDED(result); i++)
            if (images[i].type != XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR) result = XR_ERROR_VALIDATION_FAILURE;
        if (XR_SUCCEEDED(result) && !c->enumerated) {
            XrSwapchainImageMetalKHR metal[MAX_IMAGES];
            for (uint32_t i = 0; i < n; i++) metal[i] = (XrSwapchainImageMetalKHR){.type = XR_TYPE_SWAPCHAIN_IMAGE_METAL_KHR};
            result = host(handle, n, &n, (XrSwapchainImageBaseHeader *)metal);
            c->count = n;
            if (XR_SUCCEEDED(result) && load_gl()) result = build_images(c, metal);
            else if (XR_SUCCEEDED(result)) result = XR_ERROR_RUNTIME_FAILURE;
            if (XR_SUCCEEDED(result)) c->enumerated = 1;
            else drop_images(c, gl_ready > 0 && gl.GetCurrentContext());
        }
        for (uint32_t i = 0; i < n && XR_SUCCEEDED(result); i++) images[i].image = c->guest[i];
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static XrResult XRAPI_CALL acquire_image(XrSwapchain handle, const XrSwapchainImageAcquireInfo *info, uint32_t *index) {
    pthread_mutex_lock(&lock);
    struct chain *c = find_chain(handle);
    PFN_xrAcquireSwapchainImage host = c ? c->session->acquire : NULL;
    pthread_mutex_unlock(&lock);
    if (!host) return XR_ERROR_HANDLE_INVALID;
    XrResult result = host(handle, info, index);
    if (XR_SUCCEEDED(result)) {
        pthread_mutex_lock(&lock);
        if (c->handle == handle && c->gles && c->queued < MAX_IMAGES)
            c->fifo[(c->head + c->queued++) % MAX_IMAGES] = *index;
        pthread_mutex_unlock(&lock);
    }
    return result;
}

// Refresh gaze inside Monado, then select the map before the guest draws.
static XrResult XRAPI_CALL wait_image(XrSwapchain handle, const XrSwapchainImageWaitInfo *info) {
    pthread_mutex_lock(&lock);
    struct chain *c = find_chain(handle);
    PFN_xrWaitSwapchainImage host = c ? c->session->wait : NULL;
    pthread_mutex_unlock(&lock);
    if (!host) return XR_ERROR_HANDLE_INVALID;
    XrResult result = host(handle, info);
    if (XR_FAILED(result) || result == XR_TIMEOUT_EXPIRED) return result;
    pthread_mutex_lock(&lock);
    if (c->handle != handle || !c->gles || !c->session->foveation ||
        c->session->angular || !c->view_known) {
        pthread_mutex_unlock(&lock);
        return result;
    }
    struct session *s = c->session;
    if (!c->direct || !c->enumerated || c->queued != 1) result = XR_ERROR_CALL_ORDER_INVALID;
    if (XR_SUCCEEDED(result) && !s->profile) {
        XrFoveationEyeTrackedProfileCreateInfoMETA eye = {.type = XR_TYPE_FOVEATION_EYE_TRACKED_PROFILE_CREATE_INFO_META};
        const char *fixed = getenv("QXR_GLES_FOVEATION_FIXED");
        XrFoveationLevelProfileCreateInfoFB level = {.type = XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB,
            .next = fixed && !strcmp(fixed, "1") ? NULL : &eye, .level = XR_FOVEATION_LEVEL_HIGH_FB, .dynamic = XR_FOVEATION_DYNAMIC_DISABLED_FB};
        XrFoveationProfileCreateInfoFB ci = {.type = XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB, .next = &level};
        result = s->create_profile(s->handle, &ci, &s->profile);
    }
    if (XR_SUCCEEDED(result)) {
        XrSwapchainStateFoveationFB update = {.type = XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB, .profile = s->profile};
        result = s->update(handle, (const XrSwapchainStateBaseHeaderFB *)&update);
    }
    struct qxr_foveation_metal_layout layout = {.type = QXR_TYPE_FOVEATION_METAL_IMAGE_LAYOUT, .vertical_flip = XR_TRUE};
    struct qxr_foveation_metal_view view = {.view_index = c->view_index,
        .rect = {.extent = {(int32_t)c->width, (int32_t)c->height}}};
    struct qxr_foveation_metal_packed_state packed = {.type = QXR_TYPE_FOVEATION_METAL_PACKED_STATE,
        .next = &layout, .view_count = 1, .views = &view};
    struct qxr_foveation_metal_state state = {.type = QXR_TYPE_FOVEATION_METAL_STATE, .next = &packed};
    if (XR_SUCCEEDED(result)) result = s->get_map(handle, c->view_index, 0, &state);
    if (XR_SUCCEEDED(result)) {
        uint32_t index = c->fifo[c->head];
        if (s->set_texture_map((void *)c->runtime[index], state.enabled ? state.map : NULL))
            result = XR_ERROR_RUNTIME_FAILURE;
        else if (c->releases < 3 || getenv("QXR_GLES_FOVEATION_TRACE"))
            printf("gles-metal: Monado map view=%u revision=%u enabled=%u logical=%ux%u physical=%ux%u\n",
                c->view_index, state.revision, state.enabled, c->width, c->height,
                state.physical_width, state.physical_height);
        if (XR_SUCCEEDED(result) && getenv("QXR_GLES_FOVEATION_TRACE")) {
            XrFoveationEyeTrackedStateMETA eye = {.type = XR_TYPE_FOVEATION_EYE_TRACKED_STATE_META};
            XrResult r = s->get_eye(s->handle, &eye);
            printf("gles-metal: Monado eye state result=%d valid=%u centres=%.5f,%.5f/%.5f,%.5f\n", r,
                (unsigned)(eye.flags & XR_FOVEATION_EYE_TRACKED_STATE_VALID_BIT_META),
                eye.foveationCenter[0].x, eye.foveationCenter[0].y,
                eye.foveationCenter[1].x, eye.foveationCenter[1].y);
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}

// Copy each guest array layer into its imported runtime slice, restoring the
// guest's framebuffer bindings and the state glBlitFramebuffer observes.
static int copy_layers(struct chain *c, uint32_t index) {
    int read = saved_bind(GL_READ_FRAMEBUFFER_BINDING), draw = saved_bind(GL_DRAW_FRAMEBUFFER_BINDING);
    uint8_t scissor = gl.IsEnabled(GL_SCISSOR_TEST), discard = gl.IsEnabled(GL_RASTERIZER_DISCARD), mask[4];
    gl.GetBooleanv(GL_COLOR_WRITEMASK, mask);
    if (scissor) gl.Disable(GL_SCISSOR_TEST);
    if (discard) gl.Disable(GL_RASTERIZER_DISCARD);
    gl.ColorMask(1, 1, 1, 1);
    while (gl.GetError()) {}
    int ok = 1;
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, c->fbo[0]);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, c->fbo[1]);
    for (uint32_t l = 0; l < c->layers && ok; l++) {
        if (c->layers > 1)
            gl.FramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, c->guest[index], 0, (int)l);
        else
            gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->guest[index], 0);
        gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->slice[index][l], 0);
        ok = gl.CheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
             gl.CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        // GL row 0 is the bottom of the guest's image; an imported Metal
        // texture's row 0 is the top the runtime composites. Flip in the blit.
        if (ok) gl.BlitFramebuffer(0, 0, (int)c->width, (int)c->height, 0, (int)c->height, (int)c->width, 0,
                                   GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    ok = ok && !gl.GetError();
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (uint32_t)read);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, (uint32_t)draw);
    gl.ColorMask(mask[0], mask[1], mask[2], mask[3]);
    if (scissor) gl.Enable(GL_SCISSOR_TEST);
    if (discard) gl.Enable(GL_RASTERIZER_DISCARD);
    if (!ok) say("%s", "swapchain layer copy failed");
    return ok;
}

// QXR_GLES_DUMP=<dir> with QXR_GLES_DUMP_AT=<n>[,<n>...]: at those release
// counts of each copied 8-bit swapchain, write every layer of the guest's image
// as a binary PPM (top row first). Diagnostic only; it stalls on readback.
static int dump_wanted(unsigned release) {
    const char *at = getenv("QXR_GLES_DUMP_AT");
    for (const char *p = at; p && *p;) {
        char *end;
        unsigned long n = strtoul(p, &end, 10);
        if (end == p) break;
        if (n == release) return 1;
        p = *end == ',' ? end + 1 : end;
    }
    return 0;
}

// On-demand capture (QXR_CAPTURE_DIR, see gl_caps.c): returns a capture number
// when the frame just drawn should be saved, else -1. This weak default keeps
// binaries without gl_caps.c (the bridge test) linking.
__attribute__((weak)) int qxr_capture_frame_boundary(void) { return -1; }

static void dump_layers(struct chain *c, uint32_t index) {
    const char *dir = getenv("QXR_GLES_DUMP");
    int capture = c - chains == 0 ? qxr_capture_frame_boundary() : -1;
    if (capture >= 0) dir = getenv("QXR_CAPTURE_DIR");
    else if (!dir || !*dir || !dump_wanted(c->releases)) return;
    if (!dir || !*dir || c->gl_format == GL_RGBA16F) return;
    size_t row = (size_t)c->width * 4;
    uint8_t *pixels = malloc(row * c->height);
    if (!pixels) return;
    int read = saved_bind(GL_READ_FRAMEBUFFER_BINDING);
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, c->fbo[0]);
    for (uint32_t l = 0; l < c->layers; l++) {
        if (c->layers > 1)
            gl.FramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, c->guest[index], 0, (int)l);
        else
            gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->guest[index], 0);
        gl.ReadPixels(0, 0, (int)c->width, (int)c->height, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, pixels);
        char path[1024];
        if (capture >= 0)
            snprintf(path, sizeof path, "%s/capture%03d-release%u-layer%u.ppm", dir, capture, c->releases, l);
        else
            snprintf(path, sizeof path, "%s/chain%td-%ux%u-release%u-layer%u.ppm", dir, c - chains,
                     c->width, c->height, c->releases, l);
        FILE *out = fopen(path, "wb");
        if (!out) continue;
        fprintf(out, "P6\n%u %u\n255\n", c->width, c->height);
        for (uint32_t y = c->height; y-- > 0;)
            for (uint32_t x = 0; x < c->width; x++) fwrite(pixels + y * row + x * 4, 1, 3, out);
        fclose(out);
        printf("gles-metal-dump: %s\n", path);
        fflush(stdout);
    }
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (uint32_t)read);
    free(pixels);
}

static XrResult XRAPI_CALL release_image(XrSwapchain handle, const XrSwapchainImageReleaseInfo *info) {
    pthread_mutex_lock(&lock);
    struct chain *c = find_chain(handle);
    if (!c) { pthread_mutex_unlock(&lock); return XR_ERROR_HANDLE_INVALID; }
    struct session *s = c->session;
    PFN_xrReleaseSwapchainImage host = s->release;
    if (!c->gles) { pthread_mutex_unlock(&lock); return host(handle, info); }
    XrResult result = XR_SUCCESS;
    void *display = gl_ready > 0 ? gl.GetCurrentDisplay() : NULL;
    if (!c->enumerated || !c->queued) result = XR_ERROR_CALL_ORDER_INVALID;
    else if (!display || !gl.GetCurrentContext()) {
        say("%s", "xrReleaseSwapchainImage needs the guest's GLES context current");
        result = XR_ERROR_CALL_ORDER_INVALID;
    }
    if (XR_SUCCEEDED(result)) {
        uint32_t index = c->fifo[c->head];
        c->releases++;
        if (c->copied || c->direct) dump_layers(c, index);   // direct: the imported image itself
        if (c->copied && !copy_layers(c, index)) result = XR_ERROR_RUNTIME_FAILURE;
    }
    if (XR_SUCCEEDED(result) && zink_zero_copy()) {
        // KosmicKrisp runs Zink's work on its own MTLCommandQueue. Have it set the
        // session's shared event once this frame has run, and make the application
        // queue (ahead of the runtime's release) wait for that, as the ANGLE path
        // does; glFinish only if this Mesa cannot.
        uint64_t value = s->value + 1;
        if (gl.SignalMetalSharedEventMESA &&
            !gl.SignalMetalSharedEventMESA(display, gl.GetCurrentContext(), (void *)s->event, value)) {
            s->value = value;
            id<MTLCommandBuffer> wait = [s->queue commandBuffer];
            [wait encodeWaitForEvent:s->event value:value];
            [wait commit];
            if (!said_ordering++)
                say("%s", "release ordered by a Metal shared event Zink signals (zero-copy); no glFinish");
        } else {
            gl.Finish();
            if (!said_ordering++) say("%s", "release ordered by glFinish (zero-copy)");
        }
    } else if (XR_SUCCEEDED(result) && zink()) {
        // KosmicKrisp runs Zink's work on its own MTLCommandQueue, so finish GL
        // before the blit reads the slice; the blit is on the application queue the
        // session was created with, ahead of the runtime's release.
        uint32_t index = c->fifo[c->head];
        gl.Finish();
        id<MTLCommandBuffer> cb = [s->queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        for (uint32_t l = 0; l < c->layers; l++)
            [blit copyFromTexture:c->exported[index][l] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                       sourceSize:MTLSizeMake(c->width, c->height, 1) toTexture:c->runtime[index] destinationSlice:l
                 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
        [cb commit];
        if (!said_ordering++) say("%s", "release ordered by glFinish, then a Metal blit on the application queue");
    } else if (XR_SUCCEEDED(result)) {
        uint64_t value = s->value + 1;
        const intptr_t attrs[] = {
            EGL_SYNC_METAL_SHARED_EVENT_OBJECT_ANGLE, (intptr_t)s->event,
            EGL_SYNC_METAL_SHARED_EVENT_SIGNAL_VALUE_LO_ANGLE, (intptr_t)(uint32_t)value,
            EGL_SYNC_METAL_SHARED_EVENT_SIGNAL_VALUE_HI_ANGLE, (intptr_t)(uint32_t)(value >> 32),
            EGL_NONE};
        void *sync = gl.CreateSync(display, EGL_SYNC_METAL_SHARED_EVENT_ANGLE, attrs);
        if (!sync) { say("%s", "eglCreateSync(EGL_SYNC_METAL_SHARED_EVENT_ANGLE) failed"); result = XR_ERROR_RUNTIME_FAILURE; }
        else {
            // The flush commits ANGLE's work and the signal behind it.
            gl.Flush();
            if (s->last_sync) gl.DestroySync(display, s->last_sync);
            s->last_sync = sync;
            s->value = value;
            id<MTLCommandBuffer> wait = [s->queue commandBuffer];
            [wait encodeWaitForEvent:s->event value:value];
            [wait commit];
            if (!said_ordering++)
                say("%s", "release ordered by a Metal shared event on the application queue; no glFinish");
        }
    }
    if (XR_SUCCEEDED(result)) result = host(handle, info);
    if (XR_SUCCEEDED(result)) { c->head = (c->head + 1) % MAX_IMAGES; c->queued--; }
    pthread_mutex_unlock(&lock);
    return result;
}

static int direct_chain(XrSwapchain handle) {
    struct chain *c = find_chain(handle);
    return c && c->gles && c->direct;
}

// Add XR_COMPOSITION_LAYER_IMAGE_LAYOUT_VERTICAL_FLIP_BIT_FB to every projection or
// quad layer drawn from a direct swapchain, on copies of the guest's structures.
enum { MAX_END_LAYERS = 16 };
static XrResult XRAPI_CALL end_frame(XrSession handle, const XrFrameEndInfo *info) {
    pthread_mutex_lock(&lock);
    struct session *s = find_session(handle);
    PFN_xrEndFrame host = s ? s->end_frame : NULL;
    if (!host) { pthread_mutex_unlock(&lock); return XR_ERROR_HANDLE_INVALID; }
    if (!info || !host_flip || info->layerCount > MAX_END_LAYERS) {
        pthread_mutex_unlock(&lock);
        return host(handle, info);
    }
    static XrCompositionLayerProjection proj[MAX_END_LAYERS];
    static XrCompositionLayerQuad quad[MAX_END_LAYERS];
    static XrCompositionLayerImageLayoutFB flip[MAX_END_LAYERS];
    const XrCompositionLayerBaseHeader *layers[MAX_END_LAYERS];
    int changed = 0;
    for (uint32_t i = 0; i < info->layerCount; i++) {
        const XrCompositionLayerBaseHeader *l = info->layers[i];
        layers[i] = l;
        int flips = 0;
        if (l && l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const XrCompositionLayerProjection *p = (const void *)l;
            for (uint32_t v = 0; p->views && v < p->viewCount; v++) {
                const XrSwapchainSubImage *sub = &p->views[v].subImage;
                struct chain *c = find_chain(sub->swapchain);
                if (c && c->session->foveation && c->direct) {
                    if (sub->imageArrayIndex || sub->imageRect.offset.x || sub->imageRect.offset.y ||
                        sub->imageRect.extent.width != (int32_t)c->width ||
                        sub->imageRect.extent.height != (int32_t)c->height ||
                        (c->view_known && c->view_index != v)) {
                        pthread_mutex_unlock(&lock);
                        return XR_ERROR_FEATURE_UNSUPPORTED;
                    }
                    c->view_index = v;
                    c->view_known = 1;
                }
            }
            flips = p->viewCount && p->views && direct_chain(p->views[0].subImage.swapchain);
            if (flips) { proj[i] = *p; layers[i] = (const void *)&proj[i]; }
        } else if (l && l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const XrCompositionLayerQuad *q = (const void *)l;
            struct chain *c = find_chain(q->subImage.swapchain);
            if (c && c->session->foveation && c->view_known) {
                pthread_mutex_unlock(&lock);
                return XR_ERROR_FEATURE_UNSUPPORTED;
            }
            flips = direct_chain(q->subImage.swapchain);
            if (flips) { quad[i] = *q; layers[i] = (const void *)&quad[i]; }
        }
        if (flips) {
            flip[i] = (XrCompositionLayerImageLayoutFB){.type = XR_TYPE_COMPOSITION_LAYER_IMAGE_LAYOUT_FB,
                                                        .next = (void *)l->next,
                                                        .flags = XR_COMPOSITION_LAYER_IMAGE_LAYOUT_VERTICAL_FLIP_BIT_FB};
            ((XrCompositionLayerBaseHeader *)layers[i])->next = &flip[i];
            changed = 1;
        }
    }
    XrFrameEndInfo native = *info;
    if (changed) native.layers = layers;
    // Held across the call: the static copies are shared by every session.
    XrResult result = host(handle, &native);
    pthread_mutex_unlock(&lock);
    return result;
}

PFN_xrVoidFunction qgm_proc(const char *name) {
    static const struct { const char *name; PFN_xrVoidFunction fn; } table[] = {
        {"xrGetOpenGLESGraphicsRequirementsKHR", (PFN_xrVoidFunction)requirements},
        {"xrCreateSession", (PFN_xrVoidFunction)create_session},
        {"xrDestroySession", (PFN_xrVoidFunction)destroy_session},
        {"xrEnumerateSwapchainFormats", (PFN_xrVoidFunction)enumerate_formats},
        {"xrCreateSwapchain", (PFN_xrVoidFunction)create_chain},
        {"xrDestroySwapchain", (PFN_xrVoidFunction)destroy_chain},
        {"xrEnumerateSwapchainImages", (PFN_xrVoidFunction)enumerate_images},
        {"xrAcquireSwapchainImage", (PFN_xrVoidFunction)acquire_image},
        {"xrWaitSwapchainImage", (PFN_xrVoidFunction)wait_image},
        {"xrReleaseSwapchainImage", (PFN_xrVoidFunction)release_image},
        {"xrEndFrame", (PFN_xrVoidFunction)end_frame},
    };
    for (size_t i = 0; name && i < sizeof table / sizeof *table; i++)
        if (!strcmp(name, table[i].name)) return table[i].fn;
    return NULL;
}
