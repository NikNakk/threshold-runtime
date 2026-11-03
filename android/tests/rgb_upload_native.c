// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Direct ANGLE/Metal control for SourceVR's RGB detail-texture upload.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <stddef.h>
extern int printf(const char *, ...);
extern void *malloc(size_t);
extern void free(void *);
extern void exit(int);
extern char *getenv(const char *);

static GLuint shader(GLenum type, const char *source) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &source, NULL);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, NULL, log); printf("%s\n", log); exit(2); }
    return s;
}

#ifdef QXR_GUEST
int quest_fixture(void) {
    EGLDisplay d = eglGetDisplay(NULL);
#else
int main(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC platform = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    const EGLint display_attrs[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE, EGL_NONE};
    EGLDisplay d = platform(EGL_PLATFORM_ANGLE_ANGLE, NULL, display_attrs);
#endif
    EGLint major, minor, count;
    if (!eglInitialize(d, &major, &minor) || !eglBindAPI(EGL_OPENGL_ES_API)) return 2;
    const EGLint config_attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    if (!eglChooseConfig(d, config_attrs, &config, 1, &count) || count != 1) return 2;
    const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    const EGLint surface_attrs[] = {EGL_WIDTH, 2, EGL_HEIGHT, 2, EGL_NONE};
    EGLContext context = eglCreateContext(d, config, EGL_NO_CONTEXT, context_attrs);
    EGLSurface surface = eglCreatePbufferSurface(d, config, surface_attrs);
    if (!eglMakeCurrent(d, surface, surface, context)) return 2;
    printf("renderer=%s version=%s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    GLuint program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, "#version 300 es\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.0-1.0,0,1);}"));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision highp float;uniform sampler2D s;uniform int rounds;uniform float imageLod;out vec4 c;void main(){c=textureLod(s,vec2(0.25),imageLod);for(int i=0;i<rounds;i++){c.rgb=fract(c.rgb*1.0001+0.0001);}}"));
    glLinkProgram(program);
    GLint linked; glGetProgramiv(program, GL_LINK_STATUS, &linked); if (!linked) return 2;
    glUseProgram(program); glUniform1i(glGetUniformLocation(program, "s"), 0);
    GLuint target, fbo;
    glActiveTexture(GL_TEXTURE1); glGenTextures(1, &target); glBindTexture(GL_TEXTURE_2D, target);
    int stress = getenv("QXR_RGB_STRESS") != NULL;
    int extent = stress ? 1024 : 2;
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, extent, extent);
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return 2;
    glViewport(0, 0, extent, extent); glActiveTexture(GL_TEXTURE0); glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    const GLenum formats[] = {GL_RGB8, GL_RGBA8, GL_SRGB8};
    int failures = 0;
    for (unsigned test = 0; test < 6; test++) {
        unsigned c = test % 3;
        int ascending = test >= 3;
        // Keep a render pass pending while defining the next texture, as the
        // engine does when loading resources after rendering a menu frame.
        glClearColor(0.25f, 0.25f, 0.25f, 1.0f); glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (stress) {
            glUniform1i(glGetUniformLocation(program, "rounds"), 256);
            for (int draw = 0; draw < 8; draw++) glDrawArrays(GL_TRIANGLES, 0, 3);
            glUniform1i(glGetUniformLocation(program, "rounds"), 0);
        }
        if (ascending) {
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 0, 0);
            glEnable(GL_RASTERIZER_DISCARD);
        }
        GLuint texture; glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture);
        int components = formats[c] == GL_RGBA8 ? 4 : 3;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, ascending ? GL_LINEAR : GL_LINEAR_MIPMAP_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 11);
        for (int step = 0; step < 12; step++) {
            int level = ascending ? step : 11 - step;
            int size = 2048 >> level;
            size_t stride = ((size_t)size * components + 3) & ~(size_t)3;
            unsigned char *pixels = malloc(stride * size);
            if (!pixels) return 2;
            for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
                size_t p = y * stride + x * components;
                pixels[p] = 127; pixels[p + 1] = 117; pixels[p + 2] = 107;
                if (components == 4) pixels[p + 3] = 255;
            }
            glTexImage2D(GL_TEXTURE_2D, level, (GLint)formats[c], size, size, 0,
                         components == 4 ? GL_RGBA : GL_RGB, GL_UNSIGNED_BYTE, pixels);
            free(pixels);
        }
        GLenum upload_error = glGetError();
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDisable(GL_SCISSOR_TEST); glDisable(GL_RASTERIZER_DISCARD);
        unsigned char pixel[4] = {0}; GLenum draw_error = GL_NO_ERROR;
        int ok = !upload_error;
        for (int level = 0; level < 12; level++) {
            glUniform1f(glGetUniformLocation(program, "imageLod"), (float)level);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            draw_error = glGetError();
            int correct = !draw_error && pixel[3] == 255;
            if (formats[c] != GL_SRGB8) correct &= pixel[0] == 127 && pixel[1] == 117 && pixel[2] == 107;
            else correct &= pixel[0] >= 53 && pixel[0] <= 55 && pixel[1] >= 44 && pixel[1] <= 46 && pixel[2] >= 36 && pixel[2] <= 38;
            if (!correct) printf("mip=%d FAIL rgba=%u,%u,%u,%u error=0x%x\n", level, pixel[0], pixel[1], pixel[2], pixel[3], draw_error);
            ok &= correct;
        }
        printf("format=0x%x order=%s mips=12 upload_error=0x%x draw_error=0x%x rgba=%u,%u,%u,%u %s\n",
               formats[c], ascending ? "ascending" : "descending", upload_error, draw_error,
               pixel[0], pixel[1], pixel[2], pixel[3], ok ? "PASS" : "FAIL");
        failures += !ok;
        glDeleteTextures(1, &texture);
    }
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, context); eglDestroySurface(d, surface); eglTerminate(d);
    return failures ? 1 : 0;
}
