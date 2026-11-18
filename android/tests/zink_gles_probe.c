// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Surfaceless EGL + GLES probe for Mesa Zink over KosmicKrisp (zink/probe.sh).
// Checks the ES version reached, a multisampled-texture FBO (the ES 3.1 call
// ANGLE's Metal backend rejects, which left VRFS black), a compute dispatch, and
// whether the context exposes OVR_multiview / EXT_multisampled_render_to_texture.
// Exits non-zero unless ES 3.1+, the MSAA FBO and the compute readback all pass.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <stdio.h>
#include <string.h>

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
    GLenum final = glGetError();
    printf("final GL error 0x%x\n", final);
    int pass = st == GL_FRAMEBUFFER_COMPLETE && good && final == GL_NO_ERROR;
    printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
