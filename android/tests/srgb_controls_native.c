// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Numeric ANGLE/Metal sRGB controls test, also built as an Android ABI fixture.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
extern int printf(const char *, ...);
extern void exit(int);
extern int fflush(void *);
extern char *getenv(const char *);
extern char *strstr(const char *, const char *);
static int failures, checks;
static GLuint color_program, sample_program, fetch_program, mixed_program;
static GLuint output, output_fbo;
static int extent = 4;
static GLuint compile(GLenum type, const char *src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, 0);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024];
    glGetShaderInfoLog(s, sizeof log, 0, log);
    printf("shader: %s\n", log);
    exit(2);
  }
  return s;
}
static GLuint program(const char *body) {
  const char *vs = "#version 300 es\nvoid main(){vec2 "
                   "p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4("
                   "p*2.-1.,0,1);}";
  GLuint p = glCreateProgram(), v = compile(GL_VERTEX_SHADER, vs),
         f = compile(GL_FRAGMENT_SHADER, body);
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok)
    exit(2);
  return p;
}
static void error(const char *name) {
  GLenum e = glGetError();
  if (e) {
    printf("FAIL %s error=0x%x\n", name, e);
    failures++;
  }
}
static void expect(const char *name, int r, int g, int b, int a) {
  unsigned char pixel[4] = {0};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
  int want[4] = {r, g, b, a}, ok = 1;
  for (int i = 0; i < 4; i++) {
    int d = (int)pixel[i] - want[i];
    if (d < -2 || d > 2)
      ok = 0;
  }
  checks++;
  if (!ok) {
    printf("FAIL %s got=%u,%u,%u,%u want=%d,%d,%d,%d\n", name, pixel[0],
           pixel[1], pixel[2], pixel[3], r, g, b, a);
    failures++;
  }
  error(name);
}
static GLuint texture(GLenum format, int size) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexStorage2D(GL_TEXTURE_2D, 1, format, size, size);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  return t;
}
static GLuint framebuffer(GLuint t) {
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t,
                         0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    exit(2);
  return f;
}
static void color(void) {
  glUseProgram(color_program);
  glUniform4f(glGetUniformLocation(color_program, "v"), .25f, .5f, .75f, .5f);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void sample(GLuint p) {
  glBindFramebuffer(GL_FRAMEBUFFER, output_fbo);
  glViewport(0, 0, 4, 4);
  glUseProgram(p);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void writes(void) {
  GLuint t = texture(GL_SRGB8_ALPHA8, extent), f = framebuffer(t);
  glViewport(0, 0, extent, extent);
  glEnable(GL_FRAMEBUFFER_SRGB_EXT);
  color();
  expect("write encode", 137, 188, 225, 128);
  glDisable(GL_FRAMEBUFFER_SRGB_EXT);
  color();
  expect("write raw", 64, 128, 191, 128);
  glEnable(GL_FRAMEBUFFER_SRGB_EXT);
  color();
  expect("write encode again", 137, 188, 225, 128);
  // A read/linear framebuffer bind must not lose the write-control state.
  glDisable(GL_FRAMEBUFFER_SRGB_EXT);
  glBindFramebuffer(GL_FRAMEBUFFER, output_fbo);
  color();
  expect("linear target raw", 64, 128, 191, 128);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  color();
  expect("sRGB rebind raw", 64, 128, 191, 128);
  GLint encoding = 0;
  glGetFramebufferAttachmentParameteriv(
      GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
      GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &encoding);
  if (encoding != GL_SRGB) {
    printf("FAIL logical attachment encoding\n");
    failures++;
  }
  glEnable(GL_FRAMEBUFFER_SRGB_EXT);
  glClearColor(.25f, .5f, .75f, .5f);
  glClear(GL_COLOR_BUFFER_BIT);
  expect("clear encode", 137, 188, 225, 128);
  glDisable(GL_FRAMEBUFFER_SRGB_EXT);
  glClear(GL_COLOR_BUFFER_BIT);
  expect("clear raw", 64, 128, 191, 128);
  // Masked/scissored clear takes the draw-based clear path.
  glEnable(GL_FRAMEBUFFER_SRGB_EXT);
  glColorMask(1, 0, 1, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glColorMask(1, 1, 1, 1);
  expect("masked clear encode", 137, 128, 225, 128);
  glDisable(GL_FRAMEBUFFER_SRGB_EXT);
  glClear(GL_COLOR_BUFFER_BIT);
  glColorMask(1, 0, 1, 0);
  glClearColor(.5f, .5f, .5f, .5f);
  glClear(GL_COLOR_BUFFER_BIT);
  glColorMask(1, 1, 1, 1);
  expect("masked clear raw", 128, 128, 128, 128);
  glClearColor(.25f, .25f, .25f, 1);
  glEnable(GL_FRAMEBUFFER_SRGB_EXT);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glUseProgram(color_program);
  glUniform4f(glGetUniformLocation(color_program, "v"), .5f, .5f, .5f, .5f);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glDisable(GL_BLEND);
  expect("linear-space blend", 165, 165, 165, 191);
  glDeleteFramebuffers(1, &f);
  glDeleteTextures(1, &t);
}
static void samples(void) {
  const unsigned char raw[] = {64, 128, 192, 96};
  glActiveTexture(GL_TEXTURE0);
  GLuint t = texture(GL_SRGB8_ALPHA8, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, raw);
  glEnable(GL_FRAMEBUFFER_SRGB_EXT);
  sample(sample_program);
  expect("decode default", 13, 55, 134, 96);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  sample(sample_program);
  expect("texture skip", 64, 128, 192, 96);
  sample(fetch_program);
  expect("fetch ignores skip", 13, 55, 134, 96);
  sample(mixed_program);
  expect("static fetch forces decode", 13, 55, 134, 96);
  glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                  (GLfloat)GL_DECODE_EXT);
  sample(sample_program);
  expect("texture decode again", 13, 55, 134, 96);
  GLuint s;
  glGenSamplers(1, &s);
  glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindSampler(0, s);
  glSamplerParameteri(s, GL_TEXTURE_SRGB_DECODE_EXT, GL_SKIP_DECODE_EXT);
  sample(sample_program);
  expect("sampler skip", 64, 128, 192, 96);
  glSamplerParameterf(s, GL_TEXTURE_SRGB_DECODE_EXT, (GLfloat)GL_DECODE_EXT);
  sample(sample_program);
  expect("sampler decode again", 13, 55, 134, 96);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  sample(sample_program);
  expect("sampler overrides texture", 13, 55, 134, 96);
  glBindSampler(0, 0);
  sample(sample_program);
  expect("unbind sampler restores skip", 64, 128, 192, 96);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
  sample(sample_program);
  expect("swizzle skip", 192, 128, 64, 96);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, GL_DECODE_EXT);
  sample(sample_program);
  expect("swizzle decode", 134, 55, 13, 96);
  glDeleteSamplers(1, &s);
  glDeleteTextures(1, &t);
  t = texture(GL_RGBA8, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, raw);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  sample(sample_program);
  expect("linear skip unchanged", 64, 128, 192, 96);
  glDeleteTextures(1, &t);
}
static void views_and_bindings(void) {
  const unsigned char raw[] = {64, 128, 192, 96};
  GLuint t = texture(GL_SRGB8_ALPHA8, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, raw);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, t);
  GLuint s;
  glGenSamplers(1, &s);
  glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindSampler(1, s);
  GLuint p = program("#version 300 es\nprecision highp float;uniform sampler2D "
                     "a,b;out vec4 c;void main(){vec4 "
                     "x=texture(a,vec2(.25)),y=texture(b,vec2(.25));c=vec4(x.r,"
                     "y.g,x.b,y.a);}");
  glUseProgram(p);
  glUniform1i(glGetUniformLocation(p, "b"), 1);
  glActiveTexture(GL_TEXTURE0);
  sample(p);
  expect("same storage two decode views", 64, 55, 192, 96);
  glBindSampler(1, 0);
  glDeleteSamplers(1, &s);
  glDeleteTextures(1, &t);
  glDeleteProgram(p);
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D_ARRAY, t);
  glTexStorage3D(GL_TEXTURE_2D_ARRAY, 2, GL_SRGB8_ALPHA8, 2, 2, 2);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t, 1, 1);
  glViewport(0, 0, 1, 1);
  glEnable(GL_FRAMEBUFFER_SRGB_EXT);
  color();
  expect("array mip layer encode", 137, 188, 225, 128);
  glDisable(GL_FRAMEBUFFER_SRGB_EXT);
  color();
  expect("array mip layer raw", 64, 128, 191, 128);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BASE_LEVEL, 1);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 1);
  p = program(
      "#version 300 es\nprecision highp float;uniform highp sampler2DArray "
      "s;out vec4 c;void main(){c=texture(s,vec3(.25,.25,1));}");
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  sample(p);
  expect("array nonzero base skip", 64, 128, 191, 128);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_DECODE_EXT);
  sample(p);
  expect("array nonzero base decode", 13, 55, 133, 128);
  glDeleteFramebuffers(1, &f);
  glDeleteTextures(1, &t);
  glDeleteProgram(p);
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_CUBE_MAP, t);
  glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, GL_SRGB8_ALPHA8, 1, 1);
  for (int face = 0; face < 6; face++)
    glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, 0, 0, 1, 1,
                    GL_RGBA, GL_UNSIGNED_BYTE, raw);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  p = program("#version 300 es\nprecision highp float;uniform samplerCube "
              "s;out vec4 c;void main(){c=texture(s,vec3(1,0,0));}");
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  sample(p);
  expect("cube skip", 64, 128, 192, 96);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_DECODE_EXT);
  sample(p);
  expect("cube decode", 13, 55, 134, 96);
  glDeleteTextures(1, &t);
  glDeleteProgram(p);
  if (strstr((const char *)glGetString(GL_EXTENSIONS),
             "GL_EXT_texture_compression_s3tc_srgb")) {
    const unsigned char block[] = {0x10, 0x84, 0, 0, 0, 0, 0, 0};
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0,
                           GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT, 4, 4, 0, 8,
                           block);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                    GL_SKIP_DECODE_EXT);
    sample(sample_program);
    expect("DXT1 sRGB skip", 132, 130, 132, 255);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, GL_DECODE_EXT);
    sample(sample_program);
    expect("DXT1 sRGB decode", 59, 57, 59, 255);
    glDeleteTextures(1, &t);
  }
}
static void mipmaps(void) {
  const unsigned char raw[16] = {48, 64, 80, 96, 0, 0, 0, 0,
                                 0,  0,  0,  0,  0, 0, 0, 0};
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, 2, 2, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, raw);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                  GL_NEAREST_MIPMAP_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  GLuint p = program("#version 300 es\nprecision highp float;uniform sampler2D "
                     "s;out vec4 c;void main(){c=textureLod(s,vec2(.25),1.);}");
  glGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  sample(p);
  expect("mipmap default averaging", 21, 30, 39, 24);
  glGenerateMipmap(GL_TEXTURE_2D);
  sample(p);
  expect("mipmap skip averaging", 12, 16, 20, 24);
  glDeleteTextures(1, &t);
  glDeleteProgram(p);
}
static void multisample(void) {
  GLint max = 0;
  glGetIntegerv(GL_MAX_SAMPLES, &max);
  if (max < 4) {
    printf("FAIL need 4x MSAA\n");
    failures++;
    return;
  }
  GLuint t = texture(GL_SRGB8_ALPHA8, extent), resolve = framebuffer(t), r, f;
  glGenRenderbuffers(1, &r);
  glBindRenderbuffer(GL_RENDERBUFFER, r);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_SRGB8_ALPHA8, extent,
                                   extent);
  GLint realized = 0;
  glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES,
                               &realized);
  if (realized != 4) {
    printf("FAIL realized MSAA=%d\n", realized);
    failures++;
  }
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_RENDERBUFFER, r);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    exit(2);
  glViewport(0, 0, extent, extent);
  for (int on = 0; on < 3; on++) {
    if (on != 1)
      glEnable(GL_FRAMEBUFFER_SRGB_EXT);
    else
      glDisable(GL_FRAMEBUFFER_SRGB_EXT);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    color();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, f);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolve);
    glBlitFramebuffer(0, 0, extent, extent, 0, 0, extent, extent,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, resolve);
    if (on != 1)
      expect("4x MSAA encode+resolve", 137, 188, 225, 128);
    else
      expect("4x MSAA raw+resolve", 64, 128, 191, 128);
  }
  glDeleteFramebuffers(1, &f);
  glDeleteFramebuffers(1, &resolve);
  glDeleteRenderbuffers(1, &r);
  glDeleteTextures(1, &t);
}
static void mipmap3d_and_updates(void) {
  unsigned char voxels[32] = {48, 64, 80, 96};
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_3D, t);
  glTexImage3D(GL_TEXTURE_3D, 0, GL_SRGB8_ALPHA8, 2, 2, 2, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, voxels);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER,
                  GL_NEAREST_MIPMAP_NEAREST);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  glGenerateMipmap(GL_TEXTURE_3D);
  GLuint p =
      program("#version 300 es\nprecision highp float;uniform highp sampler3D "
              "s;out vec4 c;void main(){c=textureLod(s,vec3(.25),1.);}");
  sample(p);
  expect("3D mipmap skip averaging", 6, 8, 10, 12);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_SRGB_DECODE_EXT, GL_DECODE_EXT);
  sample(p);
  expect("3D mipmap decode", 0, 1, 1, 12);
  glDeleteTextures(1, &t);
  glDeleteProgram(p);
  const unsigned char pink[] = {255, 0, 255, 128},
                      white[] = {255, 255, 255, 128};
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, 1, 1, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, pink);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT,
                  GL_SKIP_DECODE_EXT);
  sample(sample_program);
  expect("mutable view before update", 255, 0, 255, 128);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                  white);
  sample(sample_program);
  expect("mutable view after sub-upload", 255, 255, 255, 128);
  glDeleteTextures(1, &t);
}
#ifndef QXR_GUEST
static void implicit_multisample(void) {
  PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC attach =
      (PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC)eglGetProcAddress(
          "glFramebufferTexture2DMultisampleEXT");
  if (!attach || !strstr((const char *)glGetString(GL_EXTENSIONS),
                         "GL_EXT_multisampled_render_to_texture")) {
    printf("SKIP implicit MSAA: extension unavailable\n");
    return;
  }
  GLuint t = texture(GL_SRGB8_ALPHA8, extent), f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  attach(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0, 4);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    exit(2);
  glViewport(0, 0, extent, extent);
  for (int i = 0; i < 3; i++) {
    if (i == 1)
      glDisable(GL_FRAMEBUFFER_SRGB_EXT);
    else
      glEnable(GL_FRAMEBUFFER_SRGB_EXT);
    color();
    if (i == 1)
      expect("implicit 4x MSAA raw", 64, 128, 191, 128);
    else
      expect("implicit 4x MSAA encode", 137, 188, 225, 128);
  }
  glDeleteFramebuffers(1, &f);
  glDeleteTextures(1, &t);
}
#endif
#ifdef QXR_GUEST
int quest_fixture(void) {
  EGLDisplay d = eglGetDisplay(0);
#else
int main(void) {
  PFNEGLGETPLATFORMDISPLAYEXTPROC platform =
      (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress(
          "eglGetPlatformDisplayEXT");
  const EGLint da[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE,
                       EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE, EGL_NONE};
  EGLDisplay d = platform(EGL_PLATFORM_ANGLE_ANGLE, 0, da);
#endif
  EGLint n, major, minor;
  EGLConfig config;
  const EGLint ca[] = {EGL_SURFACE_TYPE,
                       EGL_PBUFFER_BIT,
                       EGL_RENDERABLE_TYPE,
                       EGL_OPENGL_ES3_BIT,
                       EGL_RED_SIZE,
                       8,
                       EGL_GREEN_SIZE,
                       8,
                       EGL_BLUE_SIZE,
                       8,
                       EGL_ALPHA_SIZE,
                       8,
                       EGL_NONE};
  const EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE},
               sa[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
  if (!eglInitialize(d, &major, &minor) || !eglBindAPI(EGL_OPENGL_ES_API) ||
      !eglChooseConfig(d, ca, &config, 1, &n) || n != 1)
    return 2;
  EGLContext c = eglCreateContext(d, config, EGL_NO_CONTEXT, ctx);
  EGLSurface surface = eglCreatePbufferSurface(d, config, sa);
  if (!eglMakeCurrent(d, surface, surface, c))
    return 2;
  const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
  if (!extensions || !strstr(extensions, "GL_EXT_sRGB_write_control") ||
      !strstr(extensions, "GL_EXT_texture_sRGB_decode")) {
    printf("FAIL missing sRGB controls\n");
    return 2;
  }
  printf("renderer=%s\n", glGetString(GL_RENDERER));
  if (getenv("QXR_SRGB_FULL"))
    extent = 2040;
  color_program = program("#version 300 es\nprecision highp float;uniform vec4 "
                          "v;out vec4 c;void main(){c=v;}");
  sample_program =
      program("#version 300 es\nprecision highp float;uniform sampler2D s;out "
              "vec4 c;void main(){c=texture(s,vec2(.25));}");
  fetch_program =
      program("#version 300 es\nprecision highp float;uniform sampler2D s;out "
              "vec4 c;void main(){c=texelFetch(s,ivec2(0),0);}");
  mixed_program = program(
      "#version 300 es\nprecision highp float;uniform sampler2D s;uniform int "
      "fetch;out vec4 c;void "
      "main(){c=fetch!=0?texelFetch(s,ivec2(0),0):texture(s,vec2(.25));}");
  output = texture(GL_RGBA8, 4);
  output_fbo = framebuffer(output);
  writes();
  samples();
  views_and_bindings();
  mipmaps();
  multisample();
  printf("checking 3D mipmaps and mutable updates\n");
  fflush(0);
  mipmap3d_and_updates();
#ifndef QXR_GUEST
  printf("checking implicit MSAA\n");
  fflush(0);
  implicit_multisample();
#endif
  printf("sRGB controls: %d checks, %d failures, target=%dx%d\n", checks,
         failures, extent, extent);
  return failures ? 1 : 0;
}
