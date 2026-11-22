// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Exercise real Zink draws into an imported texture with two different maps,
// then remove the map. Read pixels through Metal at mapped logical positions.
#define main zink_baseline_main
#include "zink_gles_probe.c"
#undef main
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <math.h>
#ifdef TF_SHARED_TEST
#include <threshold_foveation.h>
#endif

int main(void) {
    if (zink_baseline_main()) return 1;
    int (*set_map)(void *, void *) = NULL;
    for (uint32_t i = 0; i < _dyld_image_count() && !set_map; i++) {
        const char *name = _dyld_get_image_name(i);
        if (!strstr(name, "libvulkan_kosmickrisp")) continue;
        void *lib = dlopen(name, RTLD_NOW | RTLD_NOLOAD);
        if (lib) { *(void **)&set_map = dlsym(lib, "kk_metal_foveation_set_texture"); dlclose(lib); }
    }
    CHECK(set_map);
#ifdef TF_SHARED_TEST
    CHECK(tf_abi_version() == TF_ABI_VERSION);
    // Bind through the shared library; KK must find the same selection.
    set_map = tf_metal_set_texture_map;
#endif
    EGLDisplay d = eglGetCurrentDisplay();
    EGLContext ctx = eglGetCurrentContext();
    export_metal_fn export_metal = (void *)eglGetProcAddress("eglExportMetalTextureMESA");
    GLuint seed; glGenTextures(1, &seed); glBindTexture(GL_TEXTURE_2D, seed);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 256, 256);
    struct mesa_metal_texture m = {0}; CHECK(!export_metal(d, ctx, seed, &m));
    id<MTLDevice> dev = ((id<MTLTexture>)m.mtl_texture).device;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:256 height:256 mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView;
    td.storageMode = MTLStorageModeShared;
    id<MTLTexture> texture = [dev newTextureWithDescriptor:td];
    PFNEGLCREATEIMAGEKHRPROC create = (void *)eglGetProcAddress("eglCreateImageKHR");
    void (*target)(GLenum, void *) = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    const EGLint attrs[] = {EGL_NONE};
    EGLImageKHR image = create(d, EGL_NO_CONTEXT, EGL_METAL_TEXTURE_ANGLE, texture, attrs);
    CHECK(image);
    GLuint t, fb, vao; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); target(GL_TEXTURE_2D, image);
    glGenFramebuffers(1, &fb); glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    const char *vs = "#version 300 es\nvoid main(){vec2 p=vec2(float((gl_VertexID&1)<<2)-1.,float((gl_VertexID&2)<<1)-1.);gl_Position=vec4(p,0.,1.);}";
    const char *fs = "#version 300 es\nprecision highp float;out vec4 o;void main(){o=vec4(gl_FragCoord.xy/256.,0.,1.);}";
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(v, 1, &vs, NULL); glCompileShader(v); glShaderSource(f, 1, &fs, NULL); glCompileShader(f);
    GLuint prog = glCreateProgram(); glAttachShader(prog, v); glAttachShader(prog, f); glLinkProgram(prog);
    GLint linked; glGetProgramiv(prog, GL_LINK_STATUS, &linked); CHECK(linked);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glUseProgram(prog); glViewport(0, 0, 256, 256);
    for (int phase = 0; phase < 3; phase++) {
        id<MTLRasterizationRateMap> map = nil;
        if (phase < 2) {
            MTLRasterizationRateLayerDescriptor *layer = [[MTLRasterizationRateLayerDescriptor alloc]
                initWithSampleCount:MTLSizeMake(4, 4, 1)];
            for (int i = 0; i < 4; i++) {
                layer.horizontal[i] = @(i == (phase ? 2 : 1) ? 1.f : .3f);
                layer.vertical[i] = @(i == (phase ? 1 : 2) ? 1.f : .4f);
            }
            MTLRasterizationRateMapDescriptor *md = [MTLRasterizationRateMapDescriptor
                rasterizationRateMapDescriptorWithScreenSize:MTLSizeMake(256, 256, 1) layer:layer];
            map = [dev newRasterizationRateMapWithDescriptor:md]; [layer release]; CHECK(map);
        }
        CHECK(!set_map(texture, map));
        glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES, 0, 3); glFinish();
        CHECK(glGetError() == GL_NO_ERROR);
        for (int y = 48; y < 256; y += 80) for (int x = 48; x < 256; x += 80) {
            MTLCoordinate2D logical = {x + .5f, y + .5f};
            MTLCoordinate2D physical = map ? [map mapScreenToPhysicalCoordinates:logical forLayer:0] : logical;
            uint8_t pixel[4];
            [texture getBytes:pixel bytesPerRow:4 fromRegion:MTLRegionMake2D((int)physical.x, (int)physical.y, 1, 1) mipmapLevel:0];
            // Compare against the coordinates returned by the unfoveated Zink path.
            int expected_y = y;
            if (abs((int)pixel[0] - x) > 5 || abs((int)pixel[1] - expected_y) > 5 || pixel[2] > 2) {
                printf("FAIL phase=%d logical=%d,%d physical=%.2f,%.2f actual=%u,%u,%u expected=%d,%d,0\n",
                    phase, x, y, physical.x, physical.y, pixel[0], pixel[1], pixel[2], x, expected_y);
                return 1;
            }
        }
        MTLSize size = map ? [map physicalSizeForLayer:0] : MTLSizeMake(256, 256, 1);
        printf("PASS map phase=%d physical=%lux%lu, 9 gradient samples\n", phase, size.width, size.height);
        [map release];
    }
    CHECK(!set_map(texture, NULL));
    printf("PASS: moving rate maps and disable preserve logical GLES fragment coordinates\n");
    return 0;
}
