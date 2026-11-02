// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Extend the GL extension list Klepton reports to a guest with extensions the
// running ANGLE really exposes. Klepton keeps a fixed, Unity-oriented list
// (kl_egl.c), so SourceVR's ToGL logs "This system DOES NOT support" sRGB write
// control, sRGB decode, S3TC/DXT and buffer storage, and takes fallback paths a
// Quest never uses. QXR_GL_EXTRA_EXTENSIONS (space-separated) replaces the
// default request list; "none" disables this. Only names ANGLE's own
// GL_EXTENSIONS string contains are ever added.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_EXTENSIONS 0x1F03
#define GL_NUM_EXTENSIONS 0x821D

extern void *(*kl_shim_override)(const char *name);
extern void *kl_shim_lookup(const char *name);

// Every GLES extension SourceVR 0.1.28's ToGL probes for and logs as missing
// under Klepton's list; only those ANGLE reports at runtime are added.
static const char *default_request =
    "GL_EXT_sRGB_write_control GL_EXT_texture_sRGB_decode GL_EXT_texture_compression_s3tc "
    "GL_EXT_texture_compression_dxt1 GL_ANGLE_texture_compression_dxt3 GL_ANGLE_texture_compression_dxt5 "
    "GL_EXT_texture_compression_s3tc_srgb GL_EXT_buffer_storage GL_EXT_clip_control "
    "GL_EXT_draw_elements_base_vertex GL_OES_draw_elements_base_vertex GL_EXT_texture_norm16 "
    "GL_EXT_discard_framebuffer GL_EXT_multisampled_render_to_texture GL_EXT_multisampled_render_to_texture2 "
    "GL_EXT_disjoint_timer_query";

static void *(*klepton_gpa)(const char *);
static const char *(*klepton_get_string)(uint32_t);
static const char *(*klepton_get_stringi)(uint32_t, uint32_t);
static void (*klepton_get_integerv)(uint32_t, int32_t *);
static const char *(*angle_get_string)(uint32_t);

enum { MAX_EXT = 128 };
static const char *names[MAX_EXT];
static int count = -1;
static char joined[8192];

static void *klepton(const char *name) {
    void *(*saved)(const char *) = kl_shim_override;
    kl_shim_override = NULL;
    void *fn = kl_shim_lookup(name);
    kl_shim_override = saved;
    return fn;
}

static int has_word(const char *list, const char *word) {
    size_t n = strlen(word);
    for (const char *p = list; p && (p = strstr(p, word)); p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return 1;
    return 0;
}

// Built on first query, which happens with the guest's context current.
static void build(void) {
    if (count >= 0) return;
    count = 0;
    int32_t base = 0;
    klepton_get_integerv(GL_NUM_EXTENSIONS, &base);
    for (int32_t i = 0; i < base && count < MAX_EXT; i++) names[count++] = klepton_get_stringi(GL_EXTENSIONS, (uint32_t)i);
    const char *request = getenv("QXR_GL_EXTRA_EXTENSIONS");
    if (!request) request = default_request;
    if (!angle_get_string) {
        const char *dir = getenv("KL_ANGLE_DIR");
        char path[1024];
        snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
        void *gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        if (gles) angle_get_string = (const char *(*)(uint32_t))dlsym(gles, "glGetString");
    }
    const char *real = angle_get_string ? angle_get_string(GL_EXTENSIONS) : NULL;
    if (getenv("QXR_GL_LIST_EXTENSIONS") && angle_get_string) {
        const char *requestable = angle_get_string(0x93A8 /* GL_REQUESTABLE_EXTENSIONS_ANGLE */);
        printf("quest-gl-angle-extensions: %s\n", real ? real : "(none)");
        printf("quest-gl-angle-requestable: %s\n", requestable ? requestable : "(none)");
        fflush(stdout);
    }
    static char copy[2048];
    snprintf(copy, sizeof copy, "%s", strcmp(request, "none") ? request : "");
    for (char *save = NULL, *word = strtok_r(copy, " ", &save); word; word = strtok_r(NULL, " ", &save)) {
        int present = 0;
        for (int i = 0; i < count; i++) present |= !strcmp(names[i], word);
        if (present || count >= MAX_EXT) continue;
        if (real && has_word(real, word)) {
            names[count++] = word;
            printf("quest-gl: advertising %s (ANGLE exposes it)\n", word);
        } else {
            printf("quest-gl: not advertising %s (ANGLE does not expose it)\n", word);
        }
    }
    joined[0] = 0;
    for (int i = 0; i < count; i++) {
        if (i) strlcat(joined, " ", sizeof joined);
        strlcat(joined, names[i], sizeof joined);
    }
    fflush(stdout);
}

static const char *x_get_string(uint32_t name) {
    if (name != GL_EXTENSIONS) return klepton_get_string(name);
    build();
    return joined;
}

static const char *x_get_stringi(uint32_t name, uint32_t index) {
    if (name != GL_EXTENSIONS) return klepton_get_stringi(name, index);
    build();
    return (int)index < count ? names[index] : "";
}

static int probing(void);
static void (*a_get_integerv)(uint32_t, int32_t *);
static void x_get_integerv(uint32_t pname, int32_t *out) {
    if (pname != GL_NUM_EXTENSIONS || !out) {
        klepton_get_integerv(pname, out);
        // With the probe on, flag limits Klepton reports above the running ANGLE.
        if (out && probing()) {
            if (!a_get_integerv) {
                const char *dir = getenv("KL_ANGLE_DIR");
                char path[1024];
                snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
                void *gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
                if (gles) a_get_integerv = (void (*)(uint32_t, int32_t *))dlsym(gles, "glGetIntegerv");
            }
            static uint32_t seen[256]; static unsigned n_seen;
            int fresh = 1;
            for (unsigned i = 0; i < n_seen; i++) fresh &= seen[i] != pname;
            if (fresh && n_seen < 256 && a_get_integerv) {
                seen[n_seen++] = pname;
                int32_t real[4] = {0};
                a_get_integerv(pname, real);
                printf("quest-gl-limit: pname=0x%x klepton=%d angle=%d%s\n", pname, out[0], real[0],
                       out[0] > real[0] && pname >= 0x0D00 ? "  <-- Klepton reports MORE" : "");
                fflush(stdout);
            }
        }
        return;
    }
    build();
    *out = count;
}

// ---- QXR_GL_UPLOAD_PROBE=1: ANGLE's real error after every texture upload ----
// Klepton's guest-facing glGetError always answers GL_NO_ERROR, so a rejected
// upload is silent and the texture samples as black. This asks ANGLE directly.
static unsigned (*angle_get_error)(void);
static void *(*up_gpa)(const char *);
static void (*k_cti2)(unsigned, int, unsigned, int, int, int, int, const void *);
static void (*k_ctsi2)(unsigned, int, int, int, int, int, unsigned, int, const void *);
static void (*k_ti2)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
static void (*k_tsi2)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
static void (*k_ts2)(unsigned, int, unsigned, int, int);
static void (*k_ti3)(unsigned, int, int, int, int, int, int, unsigned, unsigned, const void *);
static void (*k_tsi3)(unsigned, int, int, int, int, int, int, int, unsigned, unsigned, const void *);
static struct { unsigned fmt; unsigned long ok, bad; } census[64];
static unsigned logged;
static unsigned long compiled, compile_failed, linked, link_failed;

static int probing(void) {
    const char *on = getenv("QXR_GL_UPLOAD_PROBE");
    return on && on[0] == '1' && angle_get_error;
}

static void note(const char *fn, unsigned fmt, int level, int w, int h, int size) {
    if (!probing()) return;
    unsigned err = angle_get_error();
    for (int i = 0; i < 64; i++) {
        if (census[i].fmt && census[i].fmt != fmt) continue;
        census[i].fmt = fmt;
        if (err) census[i].bad++; else census[i].ok++;
        break;
    }
    if (err && logged++ < 60) {
        printf("quest-gl-upload: %s fmt=0x%x level=%d %dx%d size=%d -> GL error 0x%x\n", fn, fmt, level, w, h, size, err);
        fflush(stdout);
    }
}

void qxr_gl_upload_report(void) {
    if (!probing()) return;
    printf("quest-gl-shader: compiled=%lu compile_failed=%lu linked=%lu link_failed=%lu\n",
           compiled, compile_failed, linked, link_failed);
    for (int i = 0; i < 64 && census[i].fmt; i++)
        printf("quest-gl-upload-census: fmt=0x%x ok=%lu failed=%lu\n", census[i].fmt, census[i].ok, census[i].bad);
    fflush(stdout);
}

static void p_cti2(unsigned t, int l, unsigned f, int w, int h, int b, int n, const void *d) {
    k_cti2(t, l, f, w, h, b, n, d); note("glCompressedTexImage2D", f, l, w, h, n); }
static void p_ctsi2(unsigned t, int l, int x, int y, int w, int h, unsigned f, int n, const void *d) {
    k_ctsi2(t, l, x, y, w, h, f, n, d); note("glCompressedTexSubImage2D", f, l, w, h, n); }
// GLES 3 rejects GL_RGB8 storage specified with GL_RGBA bytes (and later RGBA
// sub-uploads into it) with GL_INVALID_OPERATION; the Quest driver accepts it,
// so SourceVR's ToGL does it. Store GL_RGBA8 and force alpha to read 1, which
// keeps RGB8 sampling semantics and makes the RGBA sub-uploads valid.
// QXR_GL_RGB8_FIX=0 disables this (diagnostic control).
static void (*k_tex_parameteri)(unsigned, unsigned, int);
static unsigned long rgb8_fixed;
static void p_ti2(unsigned t, int l, int i, int w, int h, int b, unsigned f, unsigned ty, const void *d) {
    const char *fix = getenv("QXR_GL_RGB8_FIX");
    if (i == 0x8051 /* GL_RGB8 */ && f == 0x1908 /* GL_RGBA */ && ty == 0x1401 /* GL_UNSIGNED_BYTE */ &&
        !(fix && fix[0] == '0') && k_tex_parameteri) {
        k_ti2(t, l, 0x8058 /* GL_RGBA8 */, w, h, b, f, ty, d);
        if (l == 0) k_tex_parameteri(t, 0x8E45 /* GL_TEXTURE_SWIZZLE_A */, 1 /* GL_ONE */);
        if (rgb8_fixed++ == 0) { printf("quest-gl: storing GL_RGB8 + GL_RGBA uploads as GL_RGBA8 with alpha swizzled to 1\n"); fflush(stdout); }
        note("glTexImage2D", 0x8058, l, w, h, (int)ty);
        return;
    }
    k_ti2(t, l, i, w, h, b, f, ty, d); note("glTexImage2D", (unsigned)i, l, w, h, (int)ty); }
static void p_tsi2(unsigned t, int l, int x, int y, int w, int h, unsigned f, unsigned ty, const void *d) {
    k_tsi2(t, l, x, y, w, h, f, ty, d); note("glTexSubImage2D", f, l, w, h, (int)ty); }
static void p_ts2(unsigned t, int levels, unsigned f, int w, int h) {
    k_ts2(t, levels, f, w, h); note("glTexStorage2D", f, levels, w, h, 0); }

// Shader/program status straight from ANGLE (Klepton may answer for the guest).
static void (*k_compile)(unsigned);
static void (*k_link)(unsigned);
static void (*a_get_shaderiv)(unsigned, unsigned, int32_t *);
static void (*a_get_shader_log)(unsigned, int, int *, char *);
static void (*a_get_programiv)(unsigned, unsigned, int32_t *);
static void (*a_get_program_log)(unsigned, int, int *, char *);
static void p_compile(unsigned shader) {
    k_compile(shader);
    int32_t ok = 1; a_get_shaderiv(shader, 0x8B81 /* COMPILE_STATUS */, &ok);
    if (ok) { compiled++; return; }
    char log[1024] = {0}; a_get_shader_log(shader, sizeof log, NULL, log);
    if (compile_failed++ < 20) { printf("quest-gl-shader: compile FAILED shader=%u: %.600s\n", shader, log); fflush(stdout); }
}
static void p_link(unsigned program) {
    k_link(program);
    int32_t ok = 1; a_get_programiv(program, 0x8B82 /* LINK_STATUS */, &ok);
    if (ok) { linked++; return; }
    char log[1024] = {0}; a_get_program_log(program, sizeof log, NULL, log);
    if (link_failed++ < 20) { printf("quest-gl-shader: link FAILED program=%u: %.600s\n", program, log); fflush(stdout); }
}

// The same RGB8 + RGBA fix for 3D textures (Source's colour-correction LUTs).
static void p_ti3(unsigned t, int l, int i, int w, int h, int dp, int b, unsigned f, unsigned ty, const void *d) {
    const char *fix = getenv("QXR_GL_RGB8_FIX");
    if (i == 0x8051 && f == 0x1908 && ty == 0x1401 && !(fix && fix[0] == '0') && k_tex_parameteri) {
        k_ti3(t, l, 0x8058, w, h, dp, b, f, ty, d);
        if (l == 0) k_tex_parameteri(t, 0x8E45, 1);
        if (rgb8_fixed++ == 0) { printf("quest-gl: storing GL_RGB8 + GL_RGBA uploads as GL_RGBA8 with alpha swizzled to 1\n"); fflush(stdout); }
        note("glTexImage3D", 0x8058, l, w, h, (int)ty);
        return;
    }
    k_ti3(t, l, i, w, h, dp, b, f, ty, d); note("glTexImage3D", (unsigned)i, l, w, h, (int)ty); }
static void p_tsi3(unsigned t, int l, int x, int y, int z, int w, int h, int dp, unsigned f, unsigned ty, const void *d) {
    k_tsi3(t, l, x, y, z, w, h, dp, f, ty, d); note("glTexSubImage3D", f, l, w, h, (int)ty); }

static void *probe(const char *name) {
    if (!up_gpa) return NULL;
    if (!k_ti2) {
        const char *dir = getenv("KL_ANGLE_DIR");
        char path[1024];
        snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
        void *gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        if (gles) angle_get_error = (unsigned (*)(void))dlsym(gles, "glGetError");
        *(void **)&k_cti2 = up_gpa("glCompressedTexImage2D");
        *(void **)&k_ctsi2 = up_gpa("glCompressedTexSubImage2D");
        *(void **)&k_ti2 = up_gpa("glTexImage2D");
        *(void **)&k_tsi2 = up_gpa("glTexSubImage2D");
        *(void **)&k_ts2 = up_gpa("glTexStorage2D");
        *(void **)&k_ti3 = up_gpa("glTexImage3D");
        *(void **)&k_tsi3 = up_gpa("glTexSubImage3D");
        *(void **)&k_tex_parameteri = up_gpa("glTexParameteri");
        *(void **)&k_compile = up_gpa("glCompileShader");
        *(void **)&k_link = up_gpa("glLinkProgram");
        if (gles) {
            *(void **)&a_get_shaderiv = dlsym(gles, "glGetShaderiv");
            *(void **)&a_get_shader_log = dlsym(gles, "glGetShaderInfoLog");
            *(void **)&a_get_programiv = dlsym(gles, "glGetProgramiv");
            *(void **)&a_get_program_log = dlsym(gles, "glGetProgramInfoLog");
        }
    }
    // The RGB8 fix is always on; the other wrappers only log, so only probe.
    if (!strcmp(name, "glTexImage2D") && k_ti2) return (void *)p_ti2;
    if (!strcmp(name, "glTexImage3D") && k_ti3) return (void *)p_ti3;
    if (!probing()) return NULL;
    if (!strcmp(name, "glTexSubImage3D") && k_tsi3) return (void *)p_tsi3;
    if (!strcmp(name, "glCompileShader") && k_compile && a_get_shaderiv) return (void *)p_compile;
    if (!strcmp(name, "glLinkProgram") && k_link && a_get_programiv) return (void *)p_link;
    if (!strcmp(name, "glCompressedTexImage2D") && k_cti2) return (void *)p_cti2;
    if (!strcmp(name, "glCompressedTexSubImage2D") && k_ctsi2) return (void *)p_ctsi2;
    if (!strcmp(name, "glTexSubImage2D") && k_tsi2) return (void *)p_tsi2;
    if (!strcmp(name, "glTexStorage2D") && k_ts2) return (void *)p_ts2;
    return NULL;
}

// QXR_GL_DEPTH_CLAMP=1: enable GL_EXT_depth_clamp in each guest context as it
// is made current, so geometry at the far plane (the skybox) is clamped rather
// than clipped. Only when ANGLE exposes the extension.
static unsigned (*k_make_current)(void *, void *, void *, void *);
static void (*a_enable)(unsigned);
static unsigned long clamped;
static unsigned x_make_current(void *dpy, void *draw, void *read, void *ctx) {
    unsigned ok = k_make_current(dpy, draw, read, ctx);
    if (ok && ctx && a_enable && angle_get_string) {
        const char *ext = angle_get_string(GL_EXTENSIONS);
        if (ext && has_word(ext, "GL_EXT_depth_clamp")) {
            a_enable(0x864F /* GL_DEPTH_CLAMP_EXT */);
            if (clamped++ == 0) { printf("quest-gl: GL_EXT_depth_clamp enabled in guest contexts\n"); fflush(stdout); }
        }
    }
    return ok;
}

static void *depth_clamp(const char *name) {
    const char *on = getenv("QXR_GL_DEPTH_CLAMP");
    if (!on || on[0] != '1' || strcmp(name, "eglMakeCurrent")) return NULL;
    if (!k_make_current) {
        k_make_current = (unsigned (*)(void *, void *, void *, void *))klepton("eglMakeCurrent");
        const char *dir = getenv("KL_ANGLE_DIR");
        char path[1024];
        snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
        void *gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        if (gles) {
            a_enable = (void (*)(unsigned))dlsym(gles, "glEnable");
            if (!angle_get_string) angle_get_string = (const char *(*)(uint32_t))dlsym(gles, "glGetString");
        }
    }
    return k_make_current ? (void *)x_make_current : NULL;
}

static void *wrapped(const char *name) {
    void *clamp = depth_clamp(name);
    if (clamp) return clamp;
    void *probed = probe(name);
    if (probed) return probed;
    if (!strcmp(name, "glGetString")) return (void *)x_get_string;
    if (!strcmp(name, "glGetStringi")) return (void *)x_get_stringi;
    if (!strcmp(name, "glGetIntegerv")) return (void *)x_get_integerv;
    return NULL;
}

static void *x_egl_get_proc_address(const char *name) {
    void *own = name ? wrapped(name) : NULL;
    return own ? own : klepton_gpa(name);
}

void *qxr_gl_caps_lookup(const char *name) {
    if (!klepton_gpa) {
        klepton_gpa = (void *(*)(const char *))klepton("eglGetProcAddress");
        if (!klepton_gpa) return NULL;
        up_gpa = klepton_gpa;
        klepton_get_string = (const char *(*)(uint32_t))klepton_gpa("glGetString");
        klepton_get_stringi = (const char *(*)(uint32_t, uint32_t))klepton_gpa("glGetStringi");
        klepton_get_integerv = (void (*)(uint32_t, int32_t *))klepton_gpa("glGetIntegerv");
        if (!klepton_get_string || !klepton_get_stringi || !klepton_get_integerv) { klepton_gpa = NULL; return NULL; }
    }
    const char *request = getenv("QXR_GL_EXTRA_EXTENSIONS");
    if (request && !strcmp(request, "none")) return probe(name);
    if (!strcmp(name, "eglGetProcAddress")) return (void *)x_egl_get_proc_address;
    if (!strcmp(name, "eglMakeCurrent")) return depth_clamp(name);
    return wrapped(name);
}
