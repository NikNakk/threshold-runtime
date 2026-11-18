// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Surfaceless EGL + GLES probe for Mesa Zink over KosmicKrisp (zink/probe.sh).
// Checks the ES version reached, a multisampled-texture FBO (the ES 3.1 call
// ANGLE's Metal backend rejects, which left VRFS black), a compute dispatch, and
// whether the context exposes OVR_multiview / EXT_multisampled_render_to_texture,
// the eglExportMetalTextureMESA hand-off and, built as Objective-C, the
// EGL_METAL_TEXTURE_ANGLE import (2D and an array slice). Exits non-zero unless ES 3.1+, the
// MSAA FBO, the compute readback and the Metal export all pass.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

// eglExportMetalTextureMESA (kk-zink fork): the MTLTexture behind a GL texture.
struct mesa_metal_texture { void *mtl_texture; uint32_t width, height, levels, samples; };
typedef int (*export_metal_fn)(EGLDisplay, EGLContext, unsigned, struct mesa_metal_texture *);

#ifdef __OBJC__
#import <Metal/Metal.h>
#define EGL_METAL_TEXTURE_ANGLE 0x34A7
#define EGL_METAL_TEXTURE_ARRAY_SLICE_ANGLE 0x34DD
// The zero-copy hand-off: a runtime-owned MTLTexture (2D, or one slice of a 2D
// array) imported with EGL_ANGLE_metal_texture_client_buffer, cleared from GL,
// then read back on the Metal side.
typedef int (*signal_event_fn)(EGLDisplay, EGLContext, void *, uint64_t);
// Draws a full-screen triangle in a flat colour: what an engine does, unlike a clear.
static void draw_flat(float r, float g, float b) {
    static GLuint prog;
    if (!prog) {
        const char *vs = "#version 300 es\nvoid main(){ vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0,"
                         " float((gl_VertexID & 2) << 1) - 1.0); gl_Position = vec4(p, 0.0, 1.0); }\n";
        const char *fs = "#version 300 es\nprecision mediump float; uniform vec3 c; out vec4 o;"
                         " void main(){ o = vec4(c, 1.0); }\n";
        GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(v, 1, &vs, NULL); glCompileShader(v);
        glShaderSource(f, 1, &fs, NULL); glCompileShader(f);
        prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
    }
    GLuint vao; glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glUseProgram(prog);
    glUniform3f(glGetUniformLocation(prog, "c"), r, g, b);
    glViewport(0, 0, 64, 64);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDeleteVertexArrays(1, &vao);
}

// runtime_like: an sRGB texture without MTLTextureUsagePixelFormatView, as
// Monado's swapchain images are, drawn into rather than cleared.
static int import_test(EGLDisplay d, EGLContext ctx, id<MTLDevice> device, int layers, int use_event, int runtime_like) {
    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:runtime_like ? MTLPixelFormatRGBA8Unorm_sRGB : MTLPixelFormatRGBA8Unorm
                                     width:64 height:64 mipmapped:NO];
    desc.textureType = layers > 1 ? MTLTextureType2DArray : MTLTextureType2D;
    desc.arrayLength = layers;
    desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead |
                 (runtime_like ? 0 : MTLTextureUsagePixelFormatView);
    desc.storageMode = MTLStorageModePrivate;
    id<MTLTexture> tex = [device newTextureWithDescriptor:desc];
    PFNEGLCREATEIMAGEKHRPROC create = (void *)eglGetProcAddress("eglCreateImageKHR");
    void (*target)(GLenum, void *) = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (!tex || !create || !target) { printf("import (%d layer): setup failed\n", layers); return 0; }
    int slice = layers - 1;   // the last slice, so a wrong slice shows
    const EGLint attrs[] = {EGL_METAL_TEXTURE_ARRAY_SLICE_ANGLE, slice, EGL_NONE};
    EGLImageKHR image = create(d, EGL_NO_CONTEXT, EGL_METAL_TEXTURE_ANGLE, (EGLClientBuffer)tex, attrs);
    if (!image) { printf("import (%d layer): eglCreateImage refused (0x%x)\n", layers, eglGetError()); return 0; }
    GLuint t, fb;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    target(GL_TEXTURE_2D, image);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glClearColor(1.0f, 0.5f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    // sRGB: draw linear 1.0, 0.2158, 0 so it encodes to 255,128,0 like the clear.
    if (runtime_like) draw_flat(1.0f, 0.2158f, 0.0f);
    // Either the CPU waits (glFinish), or the GPU signals a shared event that the
    // Metal readback below waits on (eglSignalMetalSharedEventMESA).
    id<MTLSharedEvent> event = nil;
    if (use_event) {
        signal_event_fn signal_event = (signal_event_fn)eglGetProcAddress("eglSignalMetalSharedEventMESA");
        event = [device newSharedEvent];
        if (!signal_event || signal_event(d, ctx, (void *)event, 1)) {
            printf("import (%d layer): eglSignalMetalSharedEventMESA failed\n", layers);
            return 0;
        }
    } else {
        glFinish();
    }
    // GL reading its own imported image (what Klepton's probes and the dump do).
    uint8_t glpx[4] = {0};
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, glpx);
    printf("import (%d layer): GL reads back %u,%u,%u,%u\n", layers, glpx[0], glpx[1], glpx[2], glpx[3]);
    // Read the slice back through a shared texture.
    MTLTextureDescriptor *rd = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:runtime_like ? MTLPixelFormatRGBA8Unorm_sRGB : MTLPixelFormatRGBA8Unorm
                                     width:64 height:64 mipmapped:NO];
    rd.storageMode = MTLStorageModeShared;
    id<MTLTexture> readback = [device newTextureWithDescriptor:rd];
    id<MTLCommandQueue> q = [device newCommandQueue];
    id<MTLCommandBuffer> cb = [q commandBuffer];
    if (event) [cb encodeWaitForEvent:event value:1];
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    [blit copyFromTexture:tex sourceSlice:slice sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
               sourceSize:MTLSizeMake(64, 64, 1) toTexture:readback destinationSlice:0 destinationLevel:0
        destinationOrigin:MTLOriginMake(0, 0, 0)];
    [blit endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    uint8_t px[4] = {0};
    [readback getBytes:px bytesPerRow:64 * 4 fromRegion:MTLRegionMake2D(32, 32, 1, 1) mipmapLevel:0];
    int ok = st == GL_FRAMEBUFFER_COMPLETE && px[0] == 255 && px[1] >= 126 && px[1] <= 129 && px[2] == 0 && px[3] == 255;
    printf("import (%d layer, slice %d, %s%s): FBO 0x%x, Metal reads %u,%u,%u,%u (%s)\n", layers, slice,
           event ? "shared event" : "glFinish", runtime_like ? ", sRGB drawn, no format views" : "", st, px[0], px[1], px[2], px[3], ok ? "ok" : "FAILED");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &t);
    return ok;
}
#endif

#define CHECK(x) do { if (!(x)) { printf("FAIL: %s (egl 0x%x)\n", #x, eglGetError()); return 1; } } while (0)

static int try_context(EGLDisplay d, EGLConfig c, int major, int minor, EGLContext *out) {
    const EGLint a[] = {EGL_CONTEXT_MAJOR_VERSION, major, EGL_CONTEXT_MINOR_VERSION, minor, EGL_NONE};
    *out = eglCreateContext(d, c, EGL_NO_CONTEXT, a);
    return *out != EGL_NO_CONTEXT;
}

int main(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    CHECK(gpd);
    EGLDisplay d = gpd(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL)   /* surfaceless takes no native display */;
    CHECK(d != EGL_NO_DISPLAY);
    EGLint maj, min;
    CHECK(eglInitialize(d, &maj, &min));
    printf("EGL %d.%d  vendor=%s\n", maj, min, eglQueryString(d, EGL_VENDOR));
    CHECK(eglBindAPI(EGL_OPENGL_ES_API));
    const EGLint ca[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
    EGLConfig cfg; EGLint n = 0;
    EGLint total = 0; eglGetConfigs(d, NULL, 0, &total);
    if (!eglChooseConfig(d, ca, &cfg, 1, &n) || n < 1) {
        const EGLint ca2[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
        if (!eglChooseConfig(d, ca2, &cfg, 1, &n) || n < 1) cfg = EGL_NO_CONFIG_KHR;
    }
    printf("configs: %d total, chosen %p; KHR_no_config_context=%d surfaceless_context=%d\n", total, (void *)cfg,
           strstr(eglQueryString(d, EGL_EXTENSIONS), "EGL_KHR_no_config_context") != NULL,
           strstr(eglQueryString(d, EGL_EXTENSIONS), "EGL_KHR_surfaceless_context") != NULL);
    EGLContext ctx = EGL_NO_CONTEXT;
    int got = 0;
    static const int vers[][2] = {{3, 2}, {3, 1}, {3, 0}, {2, 0}};
    for (int i = 0; i < 4 && !got; i++)
        if (try_context(d, cfg, vers[i][0], vers[i][1], &ctx)) { got = 1; printf("context ES %d.%d: created\n", vers[i][0], vers[i][1]); }
        else printf("context ES %d.%d: refused (0x%x)\n", vers[i][0], vers[i][1], eglGetError());
    CHECK(got);
    CHECK(eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx));
    printf("GL_VERSION  %s\nGL_RENDERER %s\nGLSL        %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER),
           glGetString(GL_SHADING_LANGUAGE_VERSION));
    if (strncmp((const char *)glGetString(GL_VERSION), "OpenGL ES 3", 11)) { printf("FAIL: below ES 3 (set MESA_GLES_VERSION_OVERRIDE)\n"); return 1; }
    GLint next = 0; glGetIntegerv(GL_NUM_EXTENSIONS, &next);
    int mv = 0, mv2 = 0, msrtt = 0;
    for (GLint i = 0; i < next; i++) {
        const char *e = (const char *)glGetStringi(GL_EXTENSIONS, i);
        mv |= !strcmp(e, "GL_OVR_multiview"); mv2 |= !strcmp(e, "GL_OVR_multiview2");
        msrtt |= !strcmp(e, "GL_EXT_multisampled_render_to_texture");
    }
    printf("extensions %d: OVR_multiview=%d OVR_multiview2=%d EXT_multisampled_render_to_texture=%d\n", next, mv, mv2, msrtt);
    GLint units = 0, combined = 0, samples = 0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &combined);
    glGetIntegerv(GL_MAX_SAMPLES, &samples);
    printf("MAX_TEXTURE_IMAGE_UNITS %d  COMBINED %d  MAX_SAMPLES %d\n", units, combined, samples);

    // The call ANGLE rejected: a 4x multisampled colour texture as an FBO attachment.
    GLuint tex, fb;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, tex);
    glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_SRGB8_ALPHA8, 1400, 1428, GL_TRUE);
    GLenum err = glGetError();
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, tex, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    printf("MSAA texture: TexStorage2DMultisample err 0x%x, FBO status 0x%x (%s)\n", err, st,
           st == GL_FRAMEBUFFER_COMPLETE ? "complete" : "INCOMPLETE");

    // A compute dispatch that writes an SSBO, read back.
    const char *cs = "#version 310 es\nlayout(local_size_x=64) in;\n"
                     "layout(std430,binding=0) buffer B { uint v[]; };\n"
                     "void main(){ v[gl_GlobalInvocationID.x] = gl_GlobalInvocationID.x * 3u; }\n";
    GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(sh, 1, &cs, NULL);
    glCompileShader(sh);
    GLint ok = 0; glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[1024]; glGetShaderInfoLog(sh, sizeof log, NULL, log); printf("compute compile FAILED: %s\n", log); return 1; }
    GLuint prog = glCreateProgram(); glAttachShader(prog, sh); glLinkProgram(prog);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    GLuint buf; glGenBuffers(1, &buf);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 256 * 4, NULL, GL_DYNAMIC_READ);
    glUseProgram(prog);
    glDispatchCompute(4, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const GLuint *v = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 256 * 4, GL_MAP_READ_BIT);
    int good = v && v[0] == 0 && v[100] == 300 && v[255] == 765;
    printf("compute: link %d, dispatch readback %s (v[100]=%u)\n", ok, good ? "correct" : "WRONG", v ? v[100] : 0);
    if (v) glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    // The swapchain hand-off: a plain 2D colour texture's MTLTexture.
    int exported = 0;
    export_metal_fn export_metal = (export_metal_fn)eglGetProcAddress("eglExportMetalTextureMESA");
    if (export_metal) {
        GLuint t2; glGenTextures(1, &t2);
        glBindTexture(GL_TEXTURE_2D, t2);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_SRGB8_ALPHA8, 1400, 1428);
        struct mesa_metal_texture m = {0};
        int r = export_metal(d, ctx, t2, &m);
        exported = r == 0 && m.mtl_texture && m.width == 1400 && m.height == 1428;
        printf("Metal export: result %d, MTLTexture %p %ux%u levels %u samples %u (%s)\n", r, m.mtl_texture,
               m.width, m.height, m.levels, m.samples, exported ? "ok" : "FAILED");
    } else {
        printf("Metal export: eglExportMetalTextureMESA not available\n");
    }
    int imported = 1;
#ifdef __OBJC__
    if (exported) {
        // The exported texture tells us KosmicKrisp's MTLDevice.
        GLuint t3; glGenTextures(1, &t3);
        glBindTexture(GL_TEXTURE_2D, t3);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
        struct mesa_metal_texture m = {0};
        export_metal(d, ctx, t3, &m);
        id<MTLDevice> device = ((id<MTLTexture>)m.mtl_texture).device;
        imported = import_test(d, ctx, device, 1, 0, 0) & import_test(d, ctx, device, 2, 1, 0) &
                   import_test(d, ctx, device, 1, 1, 1);
    }
#endif
    GLenum final = glGetError();
    printf("final GL error 0x%x\n", final);
    int pass = st == GL_FRAMEBUFFER_COMPLETE && good && exported && imported && final == GL_NO_ERROR;
    printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
