// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// The GLES counterpart of render_guest.c, built only as an Android ARM64 ELF.
// EGL/GLES come from Klepton (ANGLE on Metal) and OpenXR from quest-host, which
// serves XR_KHR_opengl_es_enable over the host runtime's XR_KHR_metal_enable.
// The colour sequence and log lines match render_guest.c, so check_render.py
// verifies Monado's composed pixels the same way.
#include <stdint.h>
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
typedef void *jobject;
typedef void *EGLDisplay;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef unsigned EGLenum;
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr_platform.h>
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern char *getenv(const char *);
extern int printf(const char *, ...);
extern int usleep(unsigned);

#define EGL_NONE 0x3038
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES3_BIT 0x0040
#define EGL_OPENGL_ES_API 0x30A0
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_TEXTURE_2D 0x0DE1
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_RGBA8 0x8058
#define GL_SCISSOR_TEST 0x0C11

#define EGL_FUNCTIONS(X) \
 X(void *, GetDisplay, (void *)) X(unsigned, Initialize, (void *, int32_t *, int32_t *)) \
 X(unsigned, BindAPI, (unsigned)) \
 X(unsigned, ChooseConfig, (void *, const int32_t *, void **, int32_t, int32_t *)) \
 X(void *, CreateContext, (void *, void *, void *, const int32_t *)) \
 X(void *, CreatePbufferSurface, (void *, void *, const int32_t *)) \
 X(unsigned, MakeCurrent, (void *, void *, void *, void *)) \
 X(unsigned, DestroySurface, (void *, void *)) X(unsigned, DestroyContext, (void *, void *))
#define GL_FUNCTIONS(X) \
 X(void, GenFramebuffers, (int, uint32_t *)) X(void, DeleteFramebuffers, (int, const uint32_t *)) \
 X(void, BindFramebuffer, (unsigned, uint32_t)) \
 X(void, FramebufferTexture2D, (unsigned, unsigned, unsigned, uint32_t, int)) \
 X(void, FramebufferTextureLayer, (unsigned, unsigned, uint32_t, int, int)) \
 X(unsigned, CheckFramebufferStatus, (unsigned)) X(void, Viewport, (int, int, int, int)) \
 X(void, ClearColor, (float, float, float, float)) X(void, Clear, (unsigned)) \
 X(void, Enable, (unsigned)) X(void, Disable, (unsigned)) X(void, Scissor, (int, int, int, int))
#define DECLARE(ret, name, args) static ret (*egl##name) args;
EGL_FUNCTIONS(DECLARE)
#undef DECLARE
#define DECLARE(ret, name, args) static ret (*gl##name) args;
GL_FUNCTIONS(DECLARE)
#undef DECLARE

#define XR_FUNCTIONS(X) \
 X(DestroyInstance) X(GetInstanceProperties) X(GetSystem) X(GetOpenGLESGraphicsRequirementsKHR) \
 X(CreateSession) X(DestroySession) X(PollEvent) X(BeginSession) X(EndSession) X(RequestExitSession) \
 X(CreateReferenceSpace) X(DestroySpace) X(EnumerateViewConfigurationViews) \
 X(EnumerateSwapchainFormats) X(CreateSwapchain) X(DestroySwapchain) X(EnumerateSwapchainImages) \
 X(AcquireSwapchainImage) X(WaitSwapchainImage) X(ReleaseSwapchainImage) \
 X(WaitFrame) X(BeginFrame) X(EndFrame) X(LocateViews)
#define DECLARE_XR(n) static PFN_xr##n xr##n;
XR_FUNCTIONS(DECLARE_XR)

#define XR_OK(call) do { XrResult result_ = (call); if (result_ != XR_SUCCESS) { \
    printf("quest-render: FAIL line=%d call=%s xr=%d\n", __LINE__, #call, result_); goto cleanup; } } while (0)
#define REQUIRE(c) do { if (!(c)) { printf("quest-render: FAIL line=%d condition=%s\n", __LINE__, #c); goto cleanup; } } while (0)

struct chain {
    XrSwapchain handle;
    XrSwapchainImageOpenGLESKHR images[8];
    unsigned image_count;
    unsigned acquired[8];
};

int quest_fixture(void) {
    int status = 1;
    const int size = getenv("QXR_RENDER_LARGE") ? 512 : 64;
    XrInstance instance = XR_NULL_HANDLE;
    XrSession session = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    void *display = 0, *config = 0, *context = 0, *surface = 0;
    uint32_t fbo = 0;
    struct chain chains[2] = {0};
    const char *separate_env = getenv("QXR_RENDER_SEPARATE");
    unsigned separate = separate_env && separate_env[0] == '1';
    const unsigned chain_count = separate ? 2 : 1;
    const unsigned array_size = separate ? 1 : 2;
    void *xrl = dlopen("libopenxr_loader.so", 2);
    void *egl = dlopen("libEGL.so", 2);
    void *gles = dlopen("libGLESv3.so", 2);
    REQUIRE(xrl && egl && gles);
#define LOAD(ret, name, args) egl##name = (ret (*) args)dlsym(egl, "egl" #name); REQUIRE(egl##name);
    EGL_FUNCTIONS(LOAD)
#undef LOAD
#define LOAD(ret, name, args) gl##name = (ret (*) args)dlsym(gles, "gl" #name); REQUIRE(gl##name);
    GL_FUNCTIONS(LOAD)
#undef LOAD
    PFN_xrGetInstanceProcAddr get = (PFN_xrGetInstanceProcAddr)dlsym(xrl, "xrGetInstanceProcAddr");
    REQUIRE(get);

    // An ordinary Android GLES 3 bring-up: display, ES3 config, context, pbuffer.
    display = eglGetDisplay(0);
    int32_t major = 0, minor = 0;
    REQUIRE(display && eglInitialize(display, &major, &minor) && eglBindAPI(EGL_OPENGL_ES_API));
    const int32_t config_attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    int32_t configs = 0;
    REQUIRE(eglChooseConfig(display, config_attrs, &config, 1, &configs) && configs >= 1 && config);
    const int32_t context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = eglCreateContext(display, config, 0, context_attrs);
    const int32_t surface_attrs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    surface = eglCreatePbufferSurface(display, config, surface_attrs);
    REQUIRE(context && surface && eglMakeCurrent(display, surface, surface, context));
    printf("quest-render: egl=%d.%d graphics=gles\n", major, minor);

    PFN_xrVoidFunction fn = 0;
    XR_OK(get(XR_NULL_HANDLE, "xrInitializeLoaderKHR", &fn));
    XrLoaderInitInfoAndroidKHR init = {XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR, 0, (void *)1, (void *)2};
    XR_OK(((PFN_xrInitializeLoaderKHR)fn)((const void *)&init));
    PFN_xrCreateInstance create;
    XR_OK(get(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction *)&create));
    const char *extensions[] = {"XR_KHR_opengl_es_enable", "XR_KHR_android_create_instance"};
    XrInstanceCreateInfoAndroidKHR android = {XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR, 0, (void *)1, (void *)2};
    XrInstanceCreateInfo ci = {.type = XR_TYPE_INSTANCE_CREATE_INFO, .next = &android,
        .applicationInfo = {.applicationName = "Quest GLES fixture", .engineName = "fixture",
                            .apiVersion = XR_MAKE_VERSION(1, 0, 0)},
        .enabledExtensionCount = 2, .enabledExtensionNames = extensions};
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
    XrGraphicsRequirementsOpenGLESKHR requirements = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    XR_OK(xrGetOpenGLESGraphicsRequirementsKHR(instance, system, &requirements));
    REQUIRE(requirements.minApiVersionSupported <= XR_MAKE_VERSION(3, 0, 0) &&
            requirements.maxApiVersionSupported >= XR_MAKE_VERSION(3, 0, 0));
    XrGraphicsBindingOpenGLESAndroidKHR binding = {.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR,
        .display = display, .config = config, .context = context};
    XrSessionCreateInfo sci = {.type = XR_TYPE_SESSION_CREATE_INFO, .next = &binding, .systemId = system};
    XR_OK(xrCreateSession(instance, &sci, &session));
    XrReferenceSpaceCreateInfo rci = {.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO, .referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL,
        .poseInReferenceSpace.orientation.w = 1};
    XR_OK(xrCreateReferenceSpace(session, &rci, &space));
    XrViewConfigurationView views[2] = {{.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}, {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    uint32_t view_count = 0;
    XR_OK(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &view_count, views));
    REQUIRE(view_count == 2 && views[0].maxImageRectWidth >= 64 && views[1].maxImageRectHeight >= 64);
    int64_t formats[64]; uint32_t format_count = 0;
    XR_OK(xrEnumerateSwapchainFormats(session, 64, &format_count, formats));
    int found = 0;
    for (unsigned i = 0; i < format_count; i++) found |= formats[i] == GL_RGBA8;
    REQUIRE(found);
    for (unsigned c = 0; c < chain_count; c++) {
        XrSwapchainCreateInfo swap = {.type = XR_TYPE_SWAPCHAIN_CREATE_INFO,
            // TRANSFER_SRC lets Monado sample each source image's top-left texel.
            .usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                          XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT,
            .format = GL_RGBA8, .sampleCount = 1, .width = size, .height = size,
            .faceCount = 1, .arraySize = array_size, .mipCount = 1};
        XR_OK(xrCreateSwapchain(session, &swap, &chains[c].handle));
        for (unsigned j = 0; j < 8; j++) chains[c].images[j].type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
        XR_OK(xrEnumerateSwapchainImages(chains[c].handle, 8, &chains[c].image_count, (void *)chains[c].images));
        REQUIRE(chains[c].image_count >= 2 && chains[c].image_count <= 8);
        for (unsigned j = 0; j < chains[c].image_count; j++) REQUIRE(chains[c].images[j].image);
        printf("quest-render: chain=%u images=%u layers=%u\n", c, chains[c].image_count, array_size);
    }
    glGenFramebuffers(1, &fbo);
    REQUIRE(fbo);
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
            uint32_t indices[2] = {0};
            for (unsigned c = 0; c < chain_count; c++) {
                XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                XR_OK(xrAcquireSwapchainImage(chains[c].handle, &acquire, &indices[c]));
                REQUIRE(indices[c] < chains[c].image_count);
                chains[c].acquired[indices[c]]++;
                XrSwapchainImageWaitInfo image_wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, .timeout = 2000000000LL};
                XR_OK(xrWaitSwapchainImage(chains[c].handle, &image_wait));
                uint32_t texture = chains[c].images[indices[c]].image;
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                for (unsigned slice = 0; slice < array_size; slice++) {
                    unsigned eye = separate ? c : slice;
                    unsigned phase = rendered / 20;
                    unsigned channel = eye == 0 ? (phase == 3 ? 0 : phase) : (phase == 3 ? 2 : (phase + 2) % 3);
                    float color[4] = {0, 0, 0, 1};
                    color[channel] = 1;
                    if (separate) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
                    else glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, (int)slice);
                    REQUIRE(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
                    glViewport(0, 0, size, size);
                    glClearColor(color[0], color[1], color[2], color[3]);
                    glClear(GL_COLOR_BUFFER_BIT);
                    // Orientation marker: the top 8 rows (highest GL rows) are
                    // white, so a vertically flipped handoff is visible.
                    glEnable(GL_SCISSOR_TEST);
                    glScissor(0, size * 7 / 8, size, size / 8);
                    glClearColor(1, 1, 1, 1);
                    glClear(GL_COLOR_BUFFER_BIT);
                    glDisable(GL_SCISSOR_TEST);
                }
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                // No glFinish: the runtime side orders the handoff on the GPU.
                XrSwapchainImageReleaseInfo release = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                XR_OK(xrReleaseSwapchainImage(chains[c].handle, &release));
            }
            for (unsigned eye = 0; eye < 2; eye++) {
                projection_views[eye].pose = located[eye].pose;
                projection_views[eye].fov = located[eye].fov;
                projection_views[eye].subImage.swapchain = chains[separate ? eye : 0].handle;
                projection_views[eye].subImage.imageArrayIndex = separate ? 0 : eye;
                projection_views[eye].subImage.imageRect.extent.width = size;
                projection_views[eye].subImage.imageRect.extent.height = size;
            }
            printf("quest-render: frame=%u phase=%u time=%lld period=%lld image0=%u image1=%u\n",
                rendered, rendered / 20, (long long)frame.predictedDisplayTime, (long long)frame.predictedDisplayPeriod, indices[0], indices[separate ? 1 : 0]);
            rendered++;
        }
        XrFrameEndInfo end = {.type = XR_TYPE_FRAME_END_INFO, .displayTime = frame.predictedDisplayTime,
            .environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE, .layerCount = frame.shouldRender ? 1u : 0u,
            .layers = frame.shouldRender ? &layer : 0};
        XR_OK(xrEndFrame(session, &end));
    }
    REQUIRE(rendered == 80);
    for (unsigned c = 0; c < chain_count; c++) {
        unsigned used = 0, repeated = 0;
        for (unsigned i = 0; i < chains[c].image_count; i++) { used += chains[c].acquired[i] != 0; repeated += chains[c].acquired[i] > 1; }
        REQUIRE(used >= 2 && repeated >= 2);
        printf("quest-render: reuse chain=%u used=%u repeated=%u\n", c, used, repeated);
    }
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
#define CLEAN_XR(call) do { XrResult result_ = (call); if (result_ != XR_SUCCESS) { \
    printf("quest-render: cleanup failed call=%s xr=%d\n", #call, result_); status = 1; } } while (0)
    if (fbo && glDeleteFramebuffers) glDeleteFramebuffers(1, &fbo);
    // Swapchains go while the context is current, so their GL names are freed.
    for (unsigned c = 0; c < chain_count; c++) if (chains[c].handle && xrDestroySwapchain) CLEAN_XR(xrDestroySwapchain(chains[c].handle));
    if (space && xrDestroySpace) CLEAN_XR(xrDestroySpace(space));
    if (session && xrDestroySession) CLEAN_XR(xrDestroySession(session));
    if (instance && xrDestroyInstance) CLEAN_XR(xrDestroyInstance(instance));
    if (display && eglMakeCurrent) eglMakeCurrent(display, 0, 0, 0);
    if (surface && eglDestroySurface) eglDestroySurface(display, surface);
    if (context && eglDestroyContext) eglDestroyContext(display, context);
    printf("quest-render: %s\n", status ? "FAIL" : "PASS");
    return status;
}
