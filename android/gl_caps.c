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
#include <unistd.h>
#include <pthread.h>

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

// QXR_GL_UPLOAD_LOG=1: one line per 2D texture definition or sub-upload, before
// it reaches ANGLE, with the bound texture and whether pixels came with the call.
static int upload_log(void) {
    const char *on = getenv("QXR_GL_UPLOAD_LOG");
    return on && on[0] == '1';
}
static void log_upload(const char *fn, unsigned target, int level, int internal, int x, int y, int w, int h,
                       unsigned format, unsigned type, const void *data) {
    if (!upload_log() || !a_get_integerv) return;
    int texture = 0, unpack = 0;
    a_get_integerv(target == 0x0DE1 ? 0x8069 /* TEXTURE_BINDING_2D */ : 0x8514 /* CUBE_MAP */, &texture);
    a_get_integerv(0x88EF /* PIXEL_UNPACK_BUFFER_BINDING */, &unpack);
    printf("quest-gl-upload-log: %s tex=%d target=0x%x level=%d internal=0x%x xy=%d,%d size=%dx%d "
           "format=0x%x type=0x%x unpack=%d data=%s\n", fn, texture, target, level, internal, x, y, w, h,
           format, type, unpack, data ? "present" : "null");
    fflush(stdout);  // keeps these lines in order with the engine's own log
}
static int compressed_split(unsigned, int, unsigned, int, int, int, int, const void *);
static void p_cti2(unsigned t, int l, unsigned f, int w, int h, int b, int n, const void *d) {
    log_upload("glCompressedTexImage2D", t, l, (int)f, 0, 0, w, h, f, 0, d);
    if (compressed_split(t, l, f, w, h, b, n, d)) { note("glCompressedTexImage2D-split", f, l, w, h, n); return; }
    k_cti2(t, l, f, w, h, b, n, d); note("glCompressedTexImage2D", f, l, w, h, n); }
static void p_ctsi2(unsigned t, int l, int x, int y, int w, int h, unsigned f, int n, const void *d) {
    log_upload("glCompressedTexSubImage2D", t, l, 0, x, y, w, h, f, 0, d);
    k_ctsi2(t, l, x, y, w, h, f, n, d); note("glCompressedTexSubImage2D", f, l, w, h, n); }
// GLES 3 rejects GL_RGB8 storage specified with GL_RGBA bytes (and later RGBA
// sub-uploads into it) with GL_INVALID_OPERATION; the Quest driver accepts it,
// so SourceVR's ToGL does it. Store GL_RGBA8 and force alpha to read 1, which
// keeps RGB8 sampling semantics and makes the RGBA sub-uploads valid.
// QXR_GL_RGB8_FIX=0 disables this (diagnostic control).
static void (*k_tex_parameteri)(unsigned, unsigned, int);
static unsigned long rgb8_fixed;

// SourceVR's RGB texture initialization can leave uploaded pixels black on
// ANGLE/Metal. Splitting storage definition from data upload, and completing
// initialization before the CPU-backed upload, preserves the authored pixels.
// The same split without the completion barrier fails the in-game A/B test.
// QXR_GL_RGB_UPLOAD_FIX=0 disables this for comparison; =1 enables it for a
// standalone ABI fixture. Other guests keep their existing path by default.
static void (*a_tex_sub_image_2d)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
static void (*a_finish)(void);
static void (*a_get_tex_parameteriv)(unsigned, unsigned, int *);
static void *(*upload_current_context)(void);
// Native-sRGB SourceVR defaults to uncompressed client-memory 2D/cube splits
// and completion before a partial upload following storage-only allocation.
// QXR_GL_SPLIT_UPLOADS=0 disables that expansion; =1 includes compressed uploads;
// =uncompressed or =compressed isolates a family for diagnostic controls.
static _Atomic int automatic_split_mode = -1;
static int split_uploads(void) {
    const char *on = getenv("QXR_GL_SPLIT_UPLOADS");
    if (!on) {
        const char *guest = getenv("KL_TARGET"), *fix = getenv("QXR_GL_RGB_UPLOAD_FIX");
        if (!guest || strcmp(guest, "sourcevr") || (fix && strcmp(fix, "1")) || !angle_get_string) return 0;
        int cached = automatic_split_mode;
        if (cached >= 0) return cached;
        const char *ext = angle_get_string(GL_EXTENSIONS);
        if (!ext) return 0; // No current context yet: don't cache a negative result.
        // Native sRGB makes the same initialization ordering defect visible in
        // font atlases. Complete uncompressed definitions and the first partial
        // upload following storage-only definitions. Compressed uploads stay as-is.
        cached = has_word(ext, "GL_EXT_sRGB_write_control") &&
                 has_word(ext, "GL_EXT_texture_sRGB_decode") ? 2 : 0;
        automatic_split_mode = cached;
        return cached;
    }
    if (!strcmp(on, "uncompressed")) return 2;
    if (!strcmp(on, "compressed")) return 3;
    return on[0] == '1';
}
static int is_face(unsigned target) { return target >= 0x8515 && target <= 0x851A; }
static _Atomic unsigned long split_count, split_compressed_count, split_sub_waits;
static pthread_mutex_t upload_context_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { void *context; int pending; } upload_contexts[64];
static unsigned upload_context_count;
static int upload_context_overflow;
// An EGL context can migrate between threads. Keep pending initialization on
// the context, not the thread or a single process-wide flag.
static int upload_context_pending(int mark) {
    void *context = upload_current_context ? upload_current_context() : NULL;
    if (!context) return 0;
    pthread_mutex_lock(&upload_context_lock);
    unsigned i;
    for (i = 0; i < upload_context_count && upload_contexts[i].context != context; i++) {}
    if (i == upload_context_count && mark) {
        if (i < 64) { upload_contexts[i].context = context; upload_context_count++; }
        else upload_context_overflow = 1;
    }
    int pending = upload_context_overflow;
    if (i < upload_context_count) {
        pending |= upload_contexts[i].pending;
        upload_contexts[i].pending = mark;
    }
    pthread_mutex_unlock(&upload_context_lock);
    return pending;
}
static int rgb_upload_fix(unsigned target, int level, int internal, int w, int h,
                           int border, unsigned format, unsigned type, const void *data) {
    int all = split_uploads() && split_uploads() != 3;
    if ((target != 0x0DE1 && !(all && is_face(target))) || !data || level < 0 || border || w <= 0 || h <= 0 ||
        (!all && ((internal != 0x8051 && internal != 0x8C41 && internal != 0x1907) ||
                  format != 0x1907 || type != 0x1401)) ||
        !a_get_integerv || !a_get_tex_parameteriv ||
        !a_tex_sub_image_2d || !a_finish || !angle_get_error) return 0;
    const char *on = getenv("QXR_GL_RGB_UPLOAD_FIX");
    const char *guest = getenv("KL_TARGET");
    if (!all && (on ? strcmp(on, "1") : (!guest || strcmp(guest, "sourcevr")))) return 0;
    int unpack = 0, immutable = 0, limit = 0;
    a_get_integerv(0x88EF /* PIXEL_UNPACK_BUFFER_BINDING */, &unpack);
    a_get_integerv(is_face(target) ? 0x851C /* MAX_CUBE_MAP_TEXTURE_SIZE */ : 0x0D33 /* MAX_TEXTURE_SIZE */, &limit);
    a_get_tex_parameteriv(is_face(target) ? 0x8513 /* TEXTURE_CUBE_MAP */ : target,
                          0x912F /* TEXTURE_IMMUTABLE_FORMAT */, &immutable);
    // NULL denotes allocation only with no unpack buffer. Do not turn an
    // invalid immutable/redefinition call into a valid sub-image write.
    if (unpack || immutable || level >= 31 || w > (limit >> level) || h > (limit >> level)) return 0;
    // Klepton's guest glGetError is already a no-op. Do not mistake an older
    // error for failure of the allocation we are about to perform.
    for (int n = 0; n < 16; n++) {
        if (!angle_get_error()) break;
        if (n == 15) return 0;
    }
    k_ti2(target, level, internal, w, h, border, format, type, NULL);
    // If allocation failed, retain the original call's behaviour.
    if (angle_get_error()) return 0;
    a_finish();
    a_tex_sub_image_2d(target, level, 0, 0, w, h, format, type, data);
    static _Atomic unsigned fixed;
    if (!fixed++) {
        printf(all ? "quest-gl: split uploads: client-memory uncompressed 2D/cube definitions complete allocation before upload\n"
                   : "quest-gl: RGB uploads allocate storage, complete initialization, then upload original pixels\n");
        fflush(stdout);
    }
    if (all) split_count++;
    return 1;
}

// Compressed counterpart, only under QXR_GL_SPLIT_UPLOADS=1.
static int compressed_split(unsigned target, int level, unsigned format, int w, int h, int border,
                            int size, const void *data) {
    if (!split_uploads() || split_uploads() == 2 || (target != 0x0DE1 && !is_face(target)) || !data || level < 0 || border ||
        w <= 0 || h <= 0 || size <= 0 || !k_ctsi2 || !a_get_integerv || !a_get_tex_parameteriv ||
        !a_finish || !angle_get_error) return 0;
    int unpack = 0, immutable = 0;
    a_get_integerv(0x88EF, &unpack);
    a_get_tex_parameteriv(is_face(target) ? 0x8513 : target, 0x912F, &immutable);
    if (unpack || immutable) return 0;
    for (int n = 0; n < 16; n++) {
        if (!angle_get_error()) break;
        if (n == 15) return 0;
    }
    k_cti2(target, level, format, w, h, border, size, NULL);
    if (angle_get_error()) return 0;
    a_finish();
    k_ctsi2(target, level, 0, 0, w, h, format, size, data);
    split_compressed_count++;
    return 1;
}

void qxr_gl_split_report(void) {
    if (!split_uploads()) return;
    printf("quest-gl: split uploads: %lu uncompressed, %lu compressed, %lu sub-upload waits\n",
           split_count, split_compressed_count, split_sub_waits);
    fflush(stdout);
}

static void upload_data(const char *fn, unsigned target, int level, int w, int h,
                        unsigned format, unsigned type, const void *data) {
    if (!getenv("QXR_GL_UPLOAD_DATA") || !a_get_integerv || target != 0x0DE1 ||
        level != 0 || w != 2048 || h != 2048) return;
    int texture = 0, unpack = 0;
    a_get_integerv(0x8069, &texture); a_get_integerv(0x88EF, &unpack);
    printf("quest-gl-upload-data: %s tex=%d %dx%d format=0x%x type=0x%x unpack=%d data=%s",
           fn, texture, w, h, format, type, unpack, data ? "present" : "null");
    if (!unpack && data && type == 0x1401 && (format == 0x1908 || format == 0x1907 || format == 0x80E1)) {
        const unsigned char *p = data;
        printf(" first12=");
        for (unsigned i = 0; i < 12; i++) printf("%s%u", i ? "," : "", p[i]);
    }
    printf("\n"); fflush(stdout);
}
static void p_ti2(unsigned t, int l, int i, int w, int h, int b, unsigned f, unsigned ty, const void *d) {
    upload_data("glTexImage2D", t, l, w, h, f, ty, d);
    log_upload("glTexImage2D", t, l, i, 0, 0, w, h, f, ty, d);
    if (!d && a_get_integerv && split_uploads() && split_uploads() != 3) {
        int unpack = 0;
        a_get_integerv(0x88EF /* PIXEL_UNPACK_BUFFER_BINDING */, &unpack);
        if (!unpack) upload_context_pending(1);
    }
    const char *fix = getenv("QXR_GL_RGB8_FIX");
    int rgb8_as_rgba = i == 0x8051 /* GL_RGB8 */ && f == 0x1908 /* GL_RGBA */ && ty == 0x1401 /* GL_UNSIGNED_BYTE */ &&
        !(fix && fix[0] == '0') && k_tex_parameteri;
    if (rgb_upload_fix(t, l, rgb8_as_rgba ? 0x8058 : i, w, h, b, f, ty, d)) {
        if (rgb8_as_rgba && l == 0) k_tex_parameteri(t, 0x8E45 /* GL_TEXTURE_SWIZZLE_A */, 1 /* GL_ONE */);
        note("glTexImage2D-rgb-upload-fix", (unsigned)i, l, w, h, (int)ty); return;
    }
    if (rgb8_as_rgba) {
        k_ti2(t, l, 0x8058 /* GL_RGBA8 */, w, h, b, f, ty, d);
        if (l == 0) k_tex_parameteri(t, 0x8E45 /* GL_TEXTURE_SWIZZLE_A */, 1 /* GL_ONE */);
        if (rgb8_fixed++ == 0) { printf("quest-gl: storing GL_RGB8 + GL_RGBA uploads as GL_RGBA8 with alpha swizzled to 1\n"); fflush(stdout); }
        note("glTexImage2D", 0x8058, l, w, h, (int)ty);
        return;
    }
    k_ti2(t, l, i, w, h, b, f, ty, d); note("glTexImage2D", (unsigned)i, l, w, h, (int)ty); }
static void p_tsi2(unsigned t, int l, int x, int y, int w, int h, unsigned f, unsigned ty, const void *d) {
    upload_data("glTexSubImage2D", t, l, w, h, f, ty, d);
    log_upload("glTexSubImage2D", t, l, 0, x, y, w, h, f, ty, d);
    if (split_uploads() && a_finish && upload_context_pending(0)) { a_finish(); split_sub_waits++; }
    k_tsi2(t, l, x, y, w, h, f, ty, d); note("glTexSubImage2D", f, l, w, h, (int)ty); }
static void p_ts2(unsigned t, int levels, unsigned f, int w, int h) {
    log_upload("glTexStorage2D", t, levels, (int)f, 0, 0, w, h, 0, 0, NULL);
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

// ---- QXR_GL_DRAW_TRACE=x,y,start_seconds,max_draws (diagnostic) ----
// After each draw inside the window, read pixel (x,y) of the bound draw
// framebuffer and, when it changes, log the program, the 2D textures on units
// 0-7 and the start of the fragment shader. Stalls the GPU; diagnostic only.
#include <time.h>
static struct {
    void *gles; int x, y; double start; long max, done; int ready;
    void (*get_integerv)(uint32_t, int32_t *);
    void (*bind_framebuffer)(unsigned, uint32_t);
    void (*bind_buffer)(unsigned, uint32_t);
    void (*read_pixels)(int, int, int, int, unsigned, unsigned, void *);
    void (*active_texture)(unsigned);
    void (*attached)(unsigned, int, int *, unsigned *);
    void (*shader_iv)(unsigned, unsigned, int32_t *);
    void (*shader_source)(unsigned, int, int *, char *);
    unsigned (*get_error)(void);
    int (*uniform_location)(unsigned, const char *);
    void (*get_uniformfv)(unsigned, int, float *);
    void (*gen_framebuffers)(int, uint32_t *);
    void (*framebuffer_texture2d)(unsigned, unsigned, unsigned, uint32_t, int);
    void (*get_tex_level_iv)(unsigned, int, unsigned, int32_t *);
    void (*bind_texture)(unsigned, uint32_t);
    void (*get_tex_parameteriv)(unsigned, unsigned, int32_t *);
    unsigned char (*is_enabled)(unsigned);
    void (*get_booleanv)(unsigned, unsigned char *);
    uint32_t dump_fbo; uint8_t before[4];
    uint32_t last_fb; uint8_t last[4]; uint32_t seen_programs[512]; unsigned n_seen;
} tr;
static void (*k_draw_arrays)(unsigned, int, int);
static void (*k_draw_elements)(unsigned, int, unsigned, const void *);
static void (*k_draw_range)(unsigned, unsigned, unsigned, int, unsigned, const void *);
static void (*k_draw_bv)(unsigned, int, unsigned, const void *, int);
static void (*k_draw_range_bv)(unsigned, unsigned, unsigned, int, unsigned, const void *, int);
static void (*k_draw_inst)(unsigned, int, unsigned, const void *, int);

static int trace_window(void) {
    if (!tr.ready) {
        tr.ready = -1;
        const char *spec = getenv("QXR_GL_DRAW_TRACE");
        double start = 0;
        if (!spec || sscanf(spec, "%d,%d,%lf,%ld", &tr.x, &tr.y, &start, &tr.max) != 4) return 0;
        const char *dir = getenv("KL_ANGLE_DIR");
        char path[1024];
        snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
        tr.gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        if (!tr.gles) return 0;
#define TS(f, n) *(void **)&tr.f = dlsym(tr.gles, n)
        TS(get_integerv, "glGetIntegerv"); TS(bind_framebuffer, "glBindFramebuffer"); TS(bind_buffer, "glBindBuffer");
        TS(read_pixels, "glReadPixels"); TS(active_texture, "glActiveTexture"); TS(attached, "glGetAttachedShaders");
        TS(shader_iv, "glGetShaderiv"); TS(shader_source, "glGetShaderSource"); TS(get_error, "glGetError");
        TS(uniform_location, "glGetUniformLocation"); TS(get_uniformfv, "glGetUniformfv");
        TS(gen_framebuffers, "glGenFramebuffers"); TS(framebuffer_texture2d, "glFramebufferTexture2D");
        TS(get_tex_level_iv, "glGetTexLevelParameteriv"); TS(bind_texture, "glBindTexture");
        TS(get_tex_parameteriv, "glGetTexParameteriv");
        TS(is_enabled, "glIsEnabled"); TS(get_booleanv, "glGetBooleanv");
#undef TS
        struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
        tr.start = now.tv_sec + now.tv_nsec / 1e9 + start;
        tr.ready = 1;
    }
    if (tr.ready < 0 || tr.done >= tr.max) return 0;
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec + now.tv_nsec / 1e9 >= tr.start;
}

// QXR_CAPTURE_DIR=<dir>: touch <dir>/go during a run to start a burst. After
// QXR_CAPTURE_DELAY frames (default 900, ~10 s at 90 Hz) it saves one frame every
// QXR_CAPTURE_EVERY frames (default 45), QXR_CAPTURE_COUNT times (default 60):
// captureNNN-draws.txt lists every draw call of that frame (program, target
// framebuffer, buffers, textures on units 0-3) and captureNNN-release*.ppm holds
// the eye images. Comparing a broken frame with a good one shows whether missing
// geometry was never drawn or was drawn and lost. No cost until triggered.
static FILE *capture_file;
static int capture_number = -1, capture_left, capture_wait, capture_frames;
static void (*c_active_texture)(unsigned);
static const char *capture_dir(void) {
    const char *dir = getenv("QXR_CAPTURE_DIR");
    return dir && *dir ? dir : NULL;
}
static long capture_env(const char *name, long fallback) {
    const char *v = getenv(name);
    long n = v ? strtol(v, NULL, 10) : 0;
    return n > 0 ? n : fallback;
}
int qxr_capture_frame_boundary(void) {
    const char *dir = capture_dir();
    if (!dir) return -1;
    int saved = -1;
    if (capture_file) { fclose(capture_file); capture_file = NULL; saved = capture_number; }
    // Look for the trigger about twice a second.
    if (!capture_left && ++capture_frames % 45 == 0) {
        char go[1024]; snprintf(go, sizeof go, "%s/go", dir);
        if (!unlink(go)) {
            capture_left = (int)capture_env("QXR_CAPTURE_COUNT", 60);
            capture_wait = (int)capture_env("QXR_CAPTURE_DELAY", 900);
            printf("quest-capture: triggered: %d frames after %d\n", capture_left, capture_wait);
            fflush(stdout);
        }
    }
    if (capture_left && --capture_wait <= 0) {
        char path[1024];
        snprintf(path, sizeof path, "%s/capture%03d-draws.txt", dir, ++capture_number);
        capture_file = fopen(path, "w");
        capture_left--;
        capture_wait = (int)capture_env("QXR_CAPTURE_EVERY", 45);
        if (!capture_left) { printf("quest-capture: burst finished at capture %d\n", capture_number); fflush(stdout); }
    }
    return saved;
}
static void capture_draw(const char *fn, int count) {
    if (!capture_file || !a_get_integerv) return;
    if (!c_active_texture && up_gpa) *(void **)&c_active_texture = up_gpa("glActiveTexture");
    int32_t program = 0, fb = 0, vao = 0, ebo = 0, vbo = 0, active = 0, tex[4] = {0};
    a_get_integerv(0x8B8D, &program); a_get_integerv(0x8CA6, &fb); a_get_integerv(0x85B5, &vao);
    a_get_integerv(0x8895, &ebo); a_get_integerv(0x8894, &vbo); a_get_integerv(0x84E0, &active);
    if (c_active_texture) {
        for (int u = 0; u < 4; u++) { c_active_texture(0x84C0 + u); a_get_integerv(0x8069, &tex[u]); }
        c_active_texture((unsigned)active);
    }
    fprintf(capture_file, "%s count=%d program=%d fb=%d vao=%d ebo=%d vbo=%d tex=%d,%d,%d,%d",
            fn, count, program, fb, vao, ebo, vbo, tex[0], tex[1], tex[2], tex[3]);
    // QXR_CAPTURE_DETAIL=1: also the draw's GL error, the framebuffer's colour
    // and depth attachments, and 2D textures on units 4-15 (consumes errors).
    if (getenv("QXR_CAPTURE_DETAIL") && c_active_texture) {
        static unsigned (*c_get_error)(void);
        static void (*c_attachment_iv)(unsigned, unsigned, unsigned, int32_t *);
        if (!c_get_error) {
            *(void **)&c_get_error = up_gpa("glGetError");
            *(void **)&c_attachment_iv = up_gpa("glGetFramebufferAttachmentParameteriv");
        }
        unsigned err = c_get_error ? c_get_error() : 0;
        int32_t color = 0, depth = 0, ctype = 0, dtype = 0;
        if (fb && c_attachment_iv) {
            c_attachment_iv(0x8CA9, 0x8CE0, 0x8CD0, &ctype); c_attachment_iv(0x8CA9, 0x8CE0, 0x8CD1, &color);
            c_attachment_iv(0x8CA9, 0x8D00, 0x8CD0, &dtype); c_attachment_iv(0x8CA9, 0x8D00, 0x8CD1, &depth);
            if (c_get_error) while (c_get_error()) {}
        }
        int32_t layer = -1, dfunc = 0; unsigned char dtest = 0, dmask = 0;
        static unsigned char (*c_is_enabled)(unsigned);
        static void (*c_get_booleanv)(unsigned, unsigned char *);
        if (!c_is_enabled) {
            *(void **)&c_is_enabled = up_gpa("glIsEnabled");
            *(void **)&c_get_booleanv = up_gpa("glGetBooleanv");
        }
        if (fb && c_attachment_iv && ctype == 0x1702) {
            c_attachment_iv(0x8CA9, 0x8CE0, 0x8CD4, &layer);
            if (c_get_error) while (c_get_error()) {}
        }
        if (c_is_enabled) dtest = c_is_enabled(0x0B71);
        if (c_get_booleanv) c_get_booleanv(0x0B72, &dmask);
        a_get_integerv(0x0B74, &dfunc);
        fprintf(capture_file, " err=0x%x color=%s%d layer=%d depth=%s%d dtest=%d dfunc=0x%x dwrite=%d units4+=", err,
                ctype == 0x1702 ? "tex" : ctype == 0x8D41 ? "rb" : "-", color, layer,
                dtype == 0x1702 ? "tex" : dtype == 0x8D41 ? "rb" : "-", depth, dtest, dfunc, dmask);
        for (int u = 4; u < 16; u++) {
            int32_t t = 0; c_active_texture(0x84C0 + u); a_get_integerv(0x8069, &t);
            fprintf(capture_file, "%s%d", u > 4 ? "," : "", t);
        }
        c_active_texture((unsigned)active);
    }
    fputc('\n', capture_file);
}

// ---- MSAA depth store for SourceVR (QXR_GL_MSAA_DEPTH_STORE, default on) ----
// Without multiview (ANGLE Metal has none) ToGL renders each eye into explicit
// MSAA renderbuffers. When the flashlight shadow map is rendered after an eye
// has been cleared, ToGL stores that eye's colour early and continues it at 1x
// in a framebuffer of the eye's swapchain layer plus a shared depth texture.
// It stores depth only for a SpaceWarp depth consumer, which this runtime does
// not have, so that eye is depth-tested against stale depth and comes out dark.
// Complete the store: before the first depth- or stencil-tested draw into such
// a framebuffer, resolve depth/stencil from the MSAA framebuffer whose colour
// was just stored. `QXR_GL_MSAA_DEPTH_STORE=0` disables it; =1 forces it on.
static struct {
    int on;                   // 0 unknown, 1 on, -1 off
    uint32_t src; int w, h;   // MSAA framebuffer whose colour was just stored
    uint32_t dst;             // 1x framebuffer with a depth texture bound since
    unsigned long done;
    void (*get_integerv)(uint32_t, int32_t *);
    void (*attachment_iv)(unsigned, unsigned, unsigned, int32_t *);
    void (*bind_fb)(unsigned, uint32_t);
    void (*bind_rb)(unsigned, uint32_t);
    void (*rb_iv)(unsigned, unsigned, int32_t *);
    void (*blit)(int, int, int, int, int, int, int, int, unsigned, unsigned);
    unsigned char (*is_enabled)(unsigned);
    void (*enable)(unsigned);
    void (*disable)(unsigned);
    unsigned (*get_error)(void);
} ds;
static int depth_store_on(void) {
    if (ds.on) return ds.on > 0;
    ds.on = -1;
    const char *v = getenv("QXR_GL_MSAA_DEPTH_STORE"), *guest = getenv("KL_TARGET");
    if (v ? strcmp(v, "1") : (!guest || strcmp(guest, "sourcevr"))) return 0;
    const char *dir = getenv("KL_ANGLE_DIR");
    char path[1024];
    snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
    void *gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    if (!gles) return 0;
#define DS(f, n) *(void **)&ds.f = dlsym(gles, n); if (!ds.f) return 0;
    DS(get_integerv, "glGetIntegerv") DS(attachment_iv, "glGetFramebufferAttachmentParameteriv")
    DS(bind_fb, "glBindFramebuffer") DS(bind_rb, "glBindRenderbuffer") DS(rb_iv, "glGetRenderbufferParameteriv")
    DS(blit, "glBlitFramebuffer") DS(is_enabled, "glIsEnabled") DS(enable, "glEnable")
    DS(disable, "glDisable") DS(get_error, "glGetError")
#undef DS
    ds.on = 1;
    printf("quest-gl: MSAA depth store for 1x continuation enabled\n"); fflush(stdout);
    return 1;
}
// Object type and name of a depth attachment of the framebuffer bound to target.
static int32_t ds_depth(unsigned target, int32_t *name) {
    int32_t type = 0;
    *name = 0;
    ds.attachment_iv(target, 0x8D00 /* DEPTH_ATTACHMENT */, 0x8CD0 /* OBJECT_TYPE */, &type);
    if (type) ds.attachment_iv(target, 0x8D00, 0x8CD1 /* OBJECT_NAME */, name);
    return type;
}
static void ds_after_blit(unsigned mask) {
    if (!depth_store_on() || !(mask & 0x4000 /* COLOR */)) return;
    int32_t read = 0, rb = 0, old = 0, samples = 0;
    ds.get_integerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &read);
    if (!read || ds_depth(0x8CA8 /* READ_FRAMEBUFFER */, &rb) != 0x8D41 /* RENDERBUFFER */) return;
    ds.get_integerv(0x8CA7 /* RENDERBUFFER_BINDING */, &old);
    ds.bind_rb(0x8D41, (uint32_t)rb);
    ds.rb_iv(0x8D41, 0x8CAB /* RENDERBUFFER_SAMPLES */, &samples);
    ds.rb_iv(0x8D41, 0x8D42 /* WIDTH */, &ds.w);
    ds.rb_iv(0x8D41, 0x8D43 /* HEIGHT */, &ds.h);
    ds.bind_rb(0x8D41, (uint32_t)old);
    while (ds.get_error()) {}
    if (samples > 1) { ds.src = (uint32_t)read; ds.dst = 0; }
}
static void ds_after_bind(unsigned target, uint32_t fb) {
    if (!ds.src || target == 0x8CA8 /* READ_FRAMEBUFFER */) return;
    if (fb == ds.src) { ds.src = ds.dst = 0; return; }   // back to the MSAA target
    int32_t name = 0;
    ds.dst = fb && ds_depth(0x8CA9 /* DRAW_FRAMEBUFFER */, &name) == 0x1702 /* TEXTURE */ ? fb : 0;
    while (ds.get_error()) {}
}
static void ds_after_invalidate(unsigned target, int n, const unsigned *atts) {
    if (!ds.src) return;
    int32_t fb = 0;
    ds.get_integerv(target == 0x8CA8 ? 0x8CAA : 0x8CA6, &fb);
    if ((uint32_t)fb != ds.src) return;
    for (int i = 0; i < n; i++)
        if (atts[i] == 0x8D00 || atts[i] == 0x821A /* DEPTH_STENCIL_ATTACHMENT */) ds.src = ds.dst = 0;
}
static void ds_before_draw(void) {
    if (!ds.dst) return;
    int32_t draw = 0;
    ds.get_integerv(0x8CA6 /* DRAW_FRAMEBUFFER_BINDING */, &draw);
    if ((uint32_t)draw != ds.dst) { ds.dst = 0; return; }
    if (!ds.is_enabled(0x0B71 /* DEPTH_TEST */) && !ds.is_enabled(0x0B90 /* STENCIL_TEST */)) return;
    int32_t read = 0, sbits_src = 0, sbits_dst = 0;
    unsigned char scissor = ds.is_enabled(0x0C11 /* SCISSOR_TEST */);
    ds.get_integerv(0x8CAA, &read);
    ds.bind_fb(0x8CA8, ds.src);
    ds.attachment_iv(0x8CA8, 0x8D00, 0x8217 /* STENCIL_SIZE */, &sbits_src);
    ds.attachment_iv(0x8CA9, 0x8D00, 0x8217, &sbits_dst);
    while (ds.get_error()) {}
    unsigned mask = 0x100 /* DEPTH */ | (sbits_src && sbits_dst ? 0x400 /* STENCIL */ : 0);
    if (scissor) ds.disable(0x0C11);
    ds.blit(0, 0, ds.w, ds.h, 0, 0, ds.w, ds.h, mask, 0x2600 /* NEAREST */);
    unsigned err = ds.get_error();
    if (scissor) ds.enable(0x0C11);
    ds.bind_fb(0x8CA8, (uint32_t)read);
    if (ds.done++ < 4 || err) {
        printf("quest-gl: MSAA depth store fb%u -> fb%u %dx%d mask=0x%x err=0x%x\n", ds.src, ds.dst, ds.w, ds.h, mask, err);
        fflush(stdout);
    }
    ds.src = ds.dst = 0;
}

extern const char *qxr_sourcevr_shader_material(void);
extern void qxr_sourcevr_shader_draw_report(const char *);
// Pixel at the trace point of the bound draw framebuffer just before a draw, so
// the trace can say whether the draw itself changed it.
static void before_draw(void) {
    if (!trace_window()) return;
    int32_t draw_fb = 0, read_fb = 0, pack = 0;
    tr.get_integerv(0x8CA6, &draw_fb); tr.get_integerv(0x8CAA, &read_fb); tr.get_integerv(0x88ED, &pack);
    memset(tr.before, 0, 4);
    if (!draw_fb) return;
    tr.bind_framebuffer(0x8CA8, (uint32_t)draw_fb);
    if (pack) tr.bind_buffer(0x88EB, 0);
    tr.read_pixels(tr.x, tr.y, 1, 1, 0x1908, 0x1401, tr.before);
    if (pack) tr.bind_buffer(0x88EB, (uint32_t)pack);
    tr.bind_framebuffer(0x8CA8, (uint32_t)read_fb);
    while (tr.get_error()) {}
}
static void after_draw(const char *fn, int count) {
    capture_draw(fn, count);
    static unsigned hand_draws;
    static int shader_probe = -1;
    if (shader_probe < 0) shader_probe = getenv("QXR_SOURCEVR_SHADER_PROBE") != NULL;
    if (shader_probe && count == 46008 && hand_draws++ < 4) {
        const char *m = qxr_sourcevr_shader_material();
        qxr_sourcevr_shader_draw_report(m ? m : "(outside IShader)");
    }
    if (!trace_window()) return;
    tr.done++;
    int32_t draw_fb = 0, read_fb = 0, pack = 0, program = 0, active = 0;
    tr.get_integerv(0x8CA6, &draw_fb); tr.get_integerv(0x8CAA, &read_fb);
    tr.get_integerv(0x88ED, &pack); tr.get_integerv(0x8B8D, &program); tr.get_integerv(0x84E0, &active);
    // QXR_GL_TRACE_TEXTURE=<unit-0 texture name>: include its draws even when
    // the chosen pixel lies outside the primitive (e.g. a small UI thumbnail).
    const char *texture_filter = getenv("QXR_GL_TRACE_TEXTURE");
    if (texture_filter) {
        int32_t texture = 0;
        tr.active_texture(0x84C0);
        tr.get_integerv(0x8069, &texture);
        tr.active_texture((unsigned)active);
        if ((unsigned)texture != (unsigned)strtoul(texture_filter, NULL, 10)) return;
    }
    if (!draw_fb) return;
    uint8_t px[4] = {0};
    tr.bind_framebuffer(0x8CA8, (uint32_t)draw_fb);
    if (pack) tr.bind_buffer(0x88EB, 0);
    tr.read_pixels(tr.x, tr.y, 1, 1, 0x1908, 0x1401, px);
    if (pack) tr.bind_buffer(0x88EB, (uint32_t)pack);
    tr.bind_framebuffer(0x8CA8, (uint32_t)read_fb);
    while (tr.get_error()) {}
    if (!texture_filter && !getenv("QXR_GL_TRACE_ALL") &&
        (uint32_t)draw_fb == tr.last_fb && !memcmp(px, tr.last, 4)) return;
    // QXR_GL_TRACE_FIX_MIN=1 (diagnostic): when a draw writes pure black, give
    // its unit-0 texture a non-mipmapped min filter, to test mip completeness.
    static int fixed_once;
    const char *fix_program = getenv("QXR_GL_TRACE_FIX_MIN");
    if (!fixed_once && !px[0] && !px[1] && !px[2] && fix_program && atoi(fix_program) == program && k_tex_parameteri) {
        int32_t t0 = 0;
        const char *unit = strchr(fix_program, ':');
        tr.active_texture(0x84C0 + (unit ? atoi(unit + 1) : 0)); tr.get_integerv(0x8069, &t0);
        if (t0) { k_tex_parameteri(0x0DE1, 0x2801, 0x2601); fixed_once = 1;
                  printf("quest-gl-draw: set GL_LINEAR min filter on texture %d (program %d)\n", t0, program); }
        tr.active_texture((unsigned)active);
    }
    int32_t tex[8] = {0};
    for (int u = 0; u < 8; u++) { tr.active_texture(0x84C0 + u); tr.get_integerv(0x8069, &tex[u]); }
    tr.active_texture((unsigned)active);
    printf("quest-gl-draw: #%ld %s count=%d fb=%d program=%d pixel %u,%u,%u,%u -> %u,%u,%u,%u tex2d=[%d %d %d %d %d %d %d %d]\n",
           tr.done, fn, count, draw_fb, program, tr.last[0], tr.last[1], tr.last[2], tr.last[3], px[0], px[1], px[2], px[3],
           tex[0], tex[1], tex[2], tex[3], tex[4], tex[5], tex[6], tex[7]);
    {
        int32_t bsrc = 0, bdst = 0, basrc = 0, badst = 0, dfunc = 0, beq = 0;
        unsigned char mask[4] = {0}, dmask = 0;
        tr.get_integerv(0x80C9, &bsrc); tr.get_integerv(0x80C8, &bdst);
        tr.get_integerv(0x80CB, &basrc); tr.get_integerv(0x80CA, &badst);
        tr.get_integerv(0x8009, &beq); tr.get_integerv(0x0B74, &dfunc);
        tr.get_booleanv(0x0C23, mask); tr.get_booleanv(0x0B72, &dmask);
        int32_t vp[4] = {0}; float dr[2] = {0};
        tr.get_integerv(0x0BA2, vp);
        int32_t clip_depth = 0;
        tr.get_integerv(0x935D /* CLIP_DEPTH_MODE_EXT */, &clip_depth);
        void (*get_floatv)(unsigned, float *) = (void (*)(unsigned, float *))dlsym(tr.gles, "glGetFloatv");
        if (get_floatv) get_floatv(0x0B70, dr);
        float offset_factor = 0, offset_units = 0;
        if (get_floatv) {
            get_floatv(0x8038 /* POLYGON_OFFSET_FACTOR */, &offset_factor);
            get_floatv(0x2A00 /* POLYGON_OFFSET_UNITS */, &offset_units);
        }
        printf("quest-gl-draw-view: #%ld viewport=%d,%d,%d,%d depthrange=%.3f,%.3f clip0=%d clip1=%d\n", tr.done + 0, vp[0], vp[1], vp[2], vp[3],
               dr[0], dr[1], tr.is_enabled(0x3000), tr.is_enabled(0x3001));
        printf("quest-gl-draw-clip-depth: #%ld mode=0x%x clamp=%d\n", tr.done, clip_depth,
               tr.is_enabled(0x864F /* DEPTH_CLAMP_EXT */));
        printf("quest-gl-draw-depth-bias: #%ld enabled=%d factor=%.9g units=%.9g\n",
               tr.done, tr.is_enabled(0x8037 /* POLYGON_OFFSET_FILL */), offset_factor, offset_units);
        while (tr.get_error()) {}
        printf("quest-gl-draw-state: #%ld before %u,%u,%u,%u blend=%d func=0x%x,0x%x alpha=0x%x,0x%x eq=0x%x depth=%d func=0x%x write=%d "
               "stencil=%d cull=%d scissor=%d colormask=%d%d%d%d\n",
               tr.done, tr.before[0], tr.before[1], tr.before[2], tr.before[3], tr.is_enabled(0x0BE2), bsrc, bdst, basrc, badst, beq,
               tr.is_enabled(0x0B71), dfunc, dmask, tr.is_enabled(0x0B90), tr.is_enabled(0x0B44), tr.is_enabled(0x0C11),
               mask[0], mask[1], mask[2], mask[3]);
    }
    int fresh = program != 0;
    for (unsigned i = 0; i < tr.n_seen; i++) fresh &= tr.seen_programs[i] != (uint32_t)program;
    if (fresh && tr.n_seen < 512) {
        tr.seen_programs[tr.n_seen++] = (uint32_t)program;
        void (*attachment_iv)(unsigned, unsigned, unsigned, int *) =
            (void (*)(unsigned, unsigned, unsigned, int *))dlsym(tr.gles, "glGetFramebufferAttachmentParameteriv");
        int encoding = 0;
        if (attachment_iv)
            attachment_iv(0x8CA9 /* DRAW_FRAMEBUFFER */, 0x8CE0 /* COLOR_ATTACHMENT0 */,
                          0x8210 /* FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING */, &encoding);
        printf("quest-gl-draw-encoding: program=%d fb=%d encoding=0x%x err=0x%x\n",
               program, draw_fb, encoding, tr.get_error());
        for (int i = 0; i <= 33; i++) {
            char name[16]; snprintf(name, sizeof name, i < 32 ? "pc[%d]" : i == 32 ? "flSRGBWrite" : "alpha_ref", i);
            int loc = tr.uniform_location((unsigned)program, name);
            float v[4] = {0};
            if (loc < 0) continue;
            tr.get_uniformfv((unsigned)program, loc, v);
            printf("quest-gl-draw-uniform: program=%d %s loc=%d = %.3f %.3f %.3f %.3f\n", program, name, loc, v[0], v[1], v[2], v[3]);
        }
        for (int i = 4; i <= 7; i++) {
            char name[16]; snprintf(name, sizeof name, "vc[%d]", i);
            int loc = tr.uniform_location((unsigned)program, name);
            float v[4] = {0};
            if (loc < 0) continue;
            tr.get_uniformfv((unsigned)program, loc, v);
            printf("quest-gl-draw-projection: program=%d %s = %.9g %.9g %.9g %.9g\n",
                   program, name, v[0], v[1], v[2], v[3]);
        }
        for (int u = 0; u < 8; u++) {
            if (!tex[u]) continue;
            int32_t minf = 0, magf = 0, base = 0, maxl = 0, immut = 0, levels = 0, w = -1, h = -1, swz = 0, internal = 0;
            tr.active_texture(0x84C0 + u);
            tr.get_tex_parameteriv(0x0DE1, 0x2801, &minf); tr.get_tex_parameteriv(0x0DE1, 0x2800, &magf);
            tr.get_tex_parameteriv(0x0DE1, 0x813C, &base); tr.get_tex_parameteriv(0x0DE1, 0x813D, &maxl);
            tr.get_tex_parameteriv(0x0DE1, 0x912F, &immut); tr.get_tex_parameteriv(0x0DE1, 0x82DF, &levels);
            tr.get_tex_parameteriv(0x0DE1, 0x8E45, &swz);
            tr.get_tex_level_iv(0x0DE1, 0, 0x1000, &w); tr.get_tex_level_iv(0x0DE1, 0, 0x1001, &h);
            tr.get_tex_level_iv(0x0DE1, 0, 0x1003 /* TEXTURE_INTERNAL_FORMAT */, &internal);
            unsigned e = tr.get_error(); while (tr.get_error()) {}
            printf("quest-gl-draw-tex: program=%d unit=%d tex=%d min=0x%x mag=0x%x base=%d max=%d immutable=%d levels=%d size=%dx%d swizzleA=0x%x err=0x%x\n",
                   program, u, tex[u], minf, magf, base, maxl, immut, levels, w, h, swz, e);
            printf("quest-gl-draw-tex-format: program=%d unit=%d tex=%d internal=0x%x\n",
                   program, u, tex[u], internal);
            // Addressing: the texture's own wrap modes and, if a sampler object
            // is bound to the unit, the sampler's (which then take precedence).
            int32_t ws = 0, wt = 0, sampler = 0, sws = 0, swt = 0;
            tr.get_tex_parameteriv(0x0DE1, 0x2802 /* WRAP_S */, &ws);
            tr.get_tex_parameteriv(0x0DE1, 0x2803 /* WRAP_T */, &wt);
            tr.get_integerv(0x8919 /* SAMPLER_BINDING */, &sampler);
            void (*sampler_iv)(unsigned, unsigned, int32_t *) =
                (void (*)(unsigned, unsigned, int32_t *))dlsym(tr.gles, "glGetSamplerParameteriv");
            if (sampler && sampler_iv) { sampler_iv((unsigned)sampler, 0x2802, &sws); sampler_iv((unsigned)sampler, 0x2803, &swt); }
            while (tr.get_error()) {}
            printf("quest-gl-draw-tex-wrap: program=%d unit=%d tex=%d wrap=0x%x,0x%x sampler=%d sampler_wrap=0x%x,0x%x\n",
                   program, u, tex[u], ws, wt, sampler, sws, swt);
        }
        // Units 8-15 (ToGL binds sampler N to unit N): texture, wrap modes, sampler.
        for (int u = 8; u < 16; u++) {
            int32_t t = 0, ws = 0, wt = 0, sampler = 0, minf = 0, magf = 0, w = -1, h = -1;
            tr.active_texture(0x84C0 + u); tr.get_integerv(0x8069, &t);
            if (!t) continue;
            tr.get_tex_parameteriv(0x0DE1, 0x2802, &ws); tr.get_tex_parameteriv(0x0DE1, 0x2803, &wt);
            tr.get_tex_parameteriv(0x0DE1, 0x2801, &minf); tr.get_tex_parameteriv(0x0DE1, 0x2800, &magf);
            tr.get_tex_level_iv(0x0DE1, 0, 0x1000, &w); tr.get_tex_level_iv(0x0DE1, 0, 0x1001, &h);
            tr.get_integerv(0x8919, &sampler);
            while (tr.get_error()) {}
            printf("quest-gl-draw-tex-wrap: program=%d unit=%d tex=%d wrap=0x%x,0x%x min=0x%x mag=0x%x size=%dx%d sampler=%d\n",
                   program, u, t, ws, wt, minf, magf, w, h, sampler);
        }
        tr.active_texture((unsigned)active);
        // Contents of every bound 2D texture's level 0: mean of a 16x16 corner.
        for (int u = 0; u < 8; u++) {
            if (!tex[u]) continue;
            if (!tr.dump_fbo) tr.gen_framebuffers(1, &tr.dump_fbo);
            uint8_t block[16 * 16 * 4] = {0};
            tr.bind_framebuffer(0x8CA8, tr.dump_fbo);
            tr.framebuffer_texture2d(0x8CA8, 0x8CE0, 0x0DE1, (uint32_t)tex[u], 0);
            int32_t status = 0; (void)status;
            if (pack) tr.bind_buffer(0x88EB, 0);
            tr.read_pixels(0, 0, 16, 16, 0x1908, 0x1401, block);
            if (pack) tr.bind_buffer(0x88EB, (uint32_t)pack);
            unsigned e = tr.get_error(); while (tr.get_error()) {}
            tr.framebuffer_texture2d(0x8CA8, 0x8CE0, 0x0DE1, 0, 0);
            tr.bind_framebuffer(0x8CA8, (uint32_t)read_fb);
            unsigned long sum[4] = {0};
            for (int i = 0; i < 256; i++) for (int c = 0; c < 4; c++) sum[c] += block[i * 4 + c];
            printf("quest-gl-draw-content: program=%d unit=%d tex=%d level0 corner mean=%lu,%lu,%lu,%lu err=0x%x\n",
                   program, u, tex[u], sum[0] / 256, sum[1] / 256, sum[2] / 256, sum[3] / 256, e);
        }
        // QXR_GL_TRACE_DUMP_UNIT=<unit>,<w>,<h>: write that unit's level 0 as a PPM.
        const char *dump_unit = getenv("QXR_GL_TRACE_DUMP_UNIT");
        int du = -1, dw = 0, dh = 0;
        if (dump_unit && sscanf(dump_unit, "%d,%d,%d", &du, &dw, &dh) == 3 && du >= 0 && du < 8 && tex[du] &&
            dw > 0 && dh > 0 && dw <= 4096 && dh <= 4096 && getenv("QXR_GLES_DUMP")) {
            uint8_t *pix = calloc((size_t)dw * dh, 4);
            tr.bind_framebuffer(0x8CA8, tr.dump_fbo);
            tr.framebuffer_texture2d(0x8CA8, 0x8CE0, 0x0DE1, (uint32_t)tex[du], 0);
            if (pack) tr.bind_buffer(0x88EB, 0);
            tr.read_pixels(0, 0, dw, dh, 0x1908, 0x1401, pix);
            if (pack) tr.bind_buffer(0x88EB, (uint32_t)pack);
            unsigned e = tr.get_error(); while (tr.get_error()) {}
            tr.framebuffer_texture2d(0x8CA8, 0x8CE0, 0x0DE1, 0, 0);
            tr.bind_framebuffer(0x8CA8, (uint32_t)read_fb);
            unsigned long nonblack = 0;
            for (size_t i = 0; i < (size_t)dw * dh; i++) nonblack += pix[i * 4] | pix[i * 4 + 1] | pix[i * 4 + 2] ? 1 : 0;
            char path[1024]; snprintf(path, sizeof path, "%s/program%d-unit%d-tex%d.ppm", getenv("QXR_GLES_DUMP"), program, du, tex[du]);
            FILE *f = fopen(path, "wb");
            if (f) { fprintf(f, "P6\n%d %d\n255\n", dw, dh);
                     for (int y = dh; y-- > 0;) for (int x = 0; x < dw; x++) fwrite(pix + ((size_t)y * dw + x) * 4, 1, 3, f);
                     fclose(f); }
            printf("quest-gl-draw-dump: %s err=0x%x nonblack=%lu of %d\n", path, e, nonblack, dw * dh);
            free(pix);
        }
        // Dump the 2D texture on unit 0 (mip 0) through a scratch framebuffer.
        const char *dir = getenv("QXR_GLES_DUMP");
        if (dir && tex[0]) {
            int32_t w = 0, h = 0, bound = 0;
            tr.active_texture(0x84C0); tr.get_integerv(0x8069, &bound);
            tr.get_tex_level_iv(0x0DE1, 0, 0x1000, &w); tr.get_tex_level_iv(0x0DE1, 0, 0x1001, &h);
            tr.active_texture((unsigned)active);
            if (w > 0 && h > 0 && w <= 4096 && h <= 4096) {
                if (!tr.dump_fbo) tr.gen_framebuffers(1, &tr.dump_fbo);
                uint8_t *pix = malloc((size_t)w * h * 4);
                tr.bind_framebuffer(0x8CA8, tr.dump_fbo);
                tr.framebuffer_texture2d(0x8CA8, 0x8CE0, 0x0DE1, (uint32_t)tex[0], 0);
                if (pack) tr.bind_buffer(0x88EB, 0);
                tr.read_pixels(0, 0, w, h, 0x1908, 0x1401, pix);
                if (pack) tr.bind_buffer(0x88EB, (uint32_t)pack);
                tr.framebuffer_texture2d(0x8CA8, 0x8CE0, 0x0DE1, 0, 0);
                tr.bind_framebuffer(0x8CA8, (uint32_t)read_fb);
                unsigned err = tr.get_error(); while (tr.get_error()) {}
                char path[1024]; snprintf(path, sizeof path, "%s/program%d-unit0-tex%d-%dx%d.ppm", dir, program, tex[0], w, h);
                FILE *f = err ? NULL : fopen(path, "wb");
                if (f) {
                    fprintf(f, "P6\n%d %d\n255\n", w, h);
                    for (int y = h; y-- > 0;) for (int x = 0; x < w; x++) fwrite(pix + ((size_t)y * w + x) * 4, 1, 3, f);
                    fclose(f);
                    printf("quest-gl-draw-texture: %s\n", path);
                } else printf("quest-gl-draw-texture: program=%d tex=%d read failed err=0x%x\n", program, tex[0], err);
                free(pix);
            }
        }
        unsigned shaders[4] = {0}; int n = 0;
        tr.attached((unsigned)program, 4, &n, shaders);
        for (int i = 0; i < n; i++) {
            int32_t type = 0; tr.shader_iv(shaders[i], 0x8B4F, &type);
            if (type != 0x8B30 && !getenv("QXR_GL_TRACE_VERTEX")) continue;   // GL_FRAGMENT_SHADER
            static char src[65536]; src[0] = 0;
            tr.shader_source(shaders[i], sizeof src, NULL, src);
            printf("quest-gl-draw-program: %d %s shader:\n%.12000s\nquest-gl-draw-program-end: %d\n", program,
                   type == 0x8B30 ? "fragment" : "vertex", src, program);
        }
    }
    fflush(stdout);
    tr.last_fb = (uint32_t)draw_fb; memcpy(tr.last, px, 4);
}
static void t_draw_arrays(unsigned m, int f, int c) { ds_before_draw(); before_draw(); k_draw_arrays(m, f, c); after_draw("glDrawArrays", c); }
static void t_draw_elements(unsigned m, int c, unsigned t, const void *i) { ds_before_draw(); before_draw(); k_draw_elements(m, c, t, i); after_draw("glDrawElements", c); }
static void t_draw_range(unsigned m, unsigned s, unsigned e, int c, unsigned t, const void *i) {
    ds_before_draw(); before_draw(); k_draw_range(m, s, e, c, t, i); after_draw("glDrawRangeElements", c); }
static void t_draw_bv(unsigned m, int c, unsigned t, const void *i, int b) { ds_before_draw(); before_draw(); k_draw_bv(m, c, t, i, b); after_draw("glDrawElementsBaseVertex", c); }
static void t_draw_range_bv(unsigned m, unsigned s, unsigned e, int c, unsigned t, const void *i, int b) {
    ds_before_draw(); before_draw(); k_draw_range_bv(m, s, e, c, t, i, b); after_draw("glDrawRangeElementsBaseVertex", c); }
static void t_draw_inst(unsigned m, int c, unsigned t, const void *i, int n) { ds_before_draw(); before_draw(); k_draw_inst(m, c, t, i, n); after_draw("glDrawElementsInstanced", c); }

// With QXR_CAPTURE_DETAIL, the capture file also lists framebuffer binds,
// attachment changes, blits, clears and invalidations between draws.
static void (*k_bind_fb)(unsigned, uint32_t);
// Klepton's glBlitFramebuffer also takes the AAPCS64 layout, so forward 64-bit.
static void (*k_blit_fb)(int, int, int, int, int, int, int, int, int64_t, int64_t);
static void (*k_fb_tex2d)(unsigned, unsigned, unsigned, uint32_t, int);
static void (*k_fb_layer)(unsigned, unsigned, uint32_t, int, int);
static void (*k_fb_rb)(unsigned, unsigned, unsigned, uint32_t);
static void (*k_clear)(unsigned);
static void (*k_invalidate)(unsigned, int, const unsigned *);
static int capture_detail(void) { return capture_file && getenv("QXR_CAPTURE_DETAIL"); }
static void t_bind_fb(unsigned t, uint32_t fb) {
    k_bind_fb(t, fb);
    ds_after_bind(t, fb);
    if (capture_detail()) fprintf(capture_file, "  glBindFramebuffer target=0x%x fb=%u\n", t, fb);
}
// mask and filter are stack arguments: 64-bit so Darwin reads the guest's
// AAPCS64 8-byte slots (see Klepton's kl_glfb.c).
static void t_blit_fb(int a, int b, int c, int d, int e, int f, int g, int h, int64_t mask64, int64_t filter64) {
    unsigned mask = (unsigned)mask64;
    int32_t rfb = 0, dfb = 0;
    if (a_get_integerv && capture_detail()) { a_get_integerv(0x8CAA, &rfb); a_get_integerv(0x8CA6, &dfb); }
    k_blit_fb(a, b, c, d, e, f, g, h, mask64, filter64);
    ds_after_blit(mask);
    if (capture_detail()) fprintf(capture_file, "  glBlitFramebuffer read=%d draw=%d src=%d,%d,%d,%d dst=%d,%d,%d,%d mask=0x%x\n",
                                  rfb, dfb, a, b, c, d, e, f, g, h, mask);
}
static void t_fb_tex2d(unsigned t, unsigned att, unsigned tt, uint32_t tex, int lvl) {
    k_fb_tex2d(t, att, tt, tex, lvl);
    if (capture_detail()) fprintf(capture_file, "  glFramebufferTexture2D att=0x%x textarget=0x%x tex=%u level=%d\n", att, tt, tex, lvl);
}
static void t_fb_layer(unsigned t, unsigned att, uint32_t tex, int lvl, int layer) {
    k_fb_layer(t, att, tex, lvl, layer);
    if (capture_detail()) fprintf(capture_file, "  glFramebufferTextureLayer att=0x%x tex=%u level=%d layer=%d\n", att, tex, lvl, layer);
}
static void t_fb_rb(unsigned t, unsigned att, unsigned rt, uint32_t rb) {
    k_fb_rb(t, att, rt, rb);
    if (capture_detail()) fprintf(capture_file, "  glFramebufferRenderbuffer att=0x%x rb=%u\n", att, rb);
}
static void t_clear(unsigned mask) {
    k_clear(mask);
    int32_t fb = 0; if (a_get_integerv) a_get_integerv(0x8CA6, &fb);
    if (capture_detail()) fprintf(capture_file, "  glClear mask=0x%x fb=%d\n", mask, fb);
}
static void t_invalidate(unsigned t, int n, const unsigned *atts) {
    k_invalidate(t, n, atts);
    ds_after_invalidate(t, n, atts);
    int32_t fb = 0; if (a_get_integerv) a_get_integerv(0x8CA6, &fb);
    if (capture_detail()) {
        fprintf(capture_file, "  glInvalidateFramebuffer fb=%d", fb);
        for (int i = 0; i < n; i++) fprintf(capture_file, " 0x%x", atts[i]);
        fputc('\n', capture_file);
    }
}

// QXR_GL_SHADER_DEBUG=<label substring>:<tex|light|detail|neutral-detail|fixed-detail-uv|no-gamma> (diagnostic):
// in fragment shaders whose ToGL label contains the substring, replace the
// output with one input, to see which term is black.
static void (*k_shader_source)(unsigned, int, const char *const *, const int *);
extern const char *qxr_sourcevr_shader_material(void);
void qxr_sourcevr_shader_draw_report(const char *material_name) {
    const char *dir = getenv("KL_ANGLE_DIR");
    char path[1024];
    snprintf(path, sizeof path, "%s/libGLESv2.dylib", dir ? dir : "vendor/out/Debug");
    void *gles = dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    if (!gles) return;
    void (*get_int)(unsigned, int *) = dlsym(gles, "glGetIntegerv");
    void (*attached)(unsigned, int, int *, unsigned *) = dlsym(gles, "glGetAttachedShaders");
    void (*source)(unsigned, int, int *, char *) = dlsym(gles, "glGetShaderSource");
    int program = 0, count = 0;
    unsigned shaders[8];
    get_int(0x8B8D, &program);
    printf("sourcevr-shader-draw: material=%s program=%d\n", material_name, program);
    if (!program) return;
    void (*active_texture)(unsigned) = dlsym(gles, "glActiveTexture");
    int (*location)(unsigned, const char *) = dlsym(gles, "glGetUniformLocation");
    void (*uniform)(unsigned, int, int *) = dlsym(gles, "glGetUniformiv");
    void (*tex_parameter)(unsigned, unsigned, int *) = dlsym(gles, "glGetTexParameteriv");
    void (*sampler_parameter)(unsigned, unsigned, int *) = dlsym(gles, "glGetSamplerParameteriv");
    int active = 0;
    get_int(0x84E0, &active);
    for (int u = 0; u <= 2; u += 2) {
        char name[16]; snprintf(name, sizeof name, "sampler%d", u);
        int loc = location((unsigned)program, name), unit = -1, texture = 0;
        if (loc >= 0) uniform((unsigned)program, loc, &unit);
        if (unit >= 0) { active_texture(0x84C0 + (unsigned)unit); get_int(0x8069, &texture); }
        printf("sourcevr-shader-draw-sampler: material=%s program=%d %s unit=%d tex=%d\n",
               material_name, program, name, unit, texture);
        if (unit >= 0 && texture) {
            int sampler = 0; get_int(0x8919, &sampler);
            const unsigned pnames[] = {0x2801, 0x813C, 0x813D, 0x884C, 0x8E42, 0x8E43, 0x8E44, 0x8E45};
            printf("sourcevr-shader-sampling-state: tex=%d sampler=%d", texture, sampler);
            for (unsigned k = 0; k < sizeof pnames / sizeof *pnames; k++) {
                int value = 0; tex_parameter(0x0DE1, pnames[k], &value);
                printf(" tex[0x%x]=0x%x", pnames[k], value);
            }
            if (sampler) { int filter = 0, compare = 0; sampler_parameter((unsigned)sampler, 0x2801, &filter);
                           sampler_parameter((unsigned)sampler, 0x884C, &compare);
                           printf(" sampler-min=0x%x sampler-compare=0x%x", filter, compare); }
            printf("\n");
        }
    }
    active_texture((unsigned)active);
    attached((unsigned)program, 8, &count, shaders);
    for (int i = 0; i < count; i++) {
        char src[65536]; src[0] = 0;
        source(shaders[i], sizeof src, NULL, src);
        const char *dump = getenv("QXR_GL_PROGRAM_DUMP");
        if (dump && strstr(material_name, "player_alt")) {
            char file[1024]; snprintf(file, sizeof file, "%s/program%d-shader%u.glsl", dump, program, shaders[i]);
            FILE *out = fopen(file, "w");
            if (out) { fputs(src, out); fclose(out); }
        }
        const char *label = strstr(src, "label:");
        if (label) printf("sourcevr-shader-draw-label: material=%s program=%d %.*s\n",
                          material_name, program, (int)strcspn(label, "\r\n"), label);
    }
    fflush(stdout);
}
static void t_shader_source(unsigned shader, int count, const char *const *strings, const int *lengths) {
    const char *spec = getenv("QXR_GL_SHADER_DEBUG");
    const char *colon = spec ? strrchr(spec, ':') : NULL;
    size_t total = 0;
    for (int i = 0; i < count; i++) total += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
    char *src = malloc(total + 1), *at = src;
    for (int i = 0; i < count; i++) {
        size_t n = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
        memcpy(at, strings[i], n); at += n;
    }
    *at = 0;
    const char *material_name = qxr_sourcevr_shader_material();
    const char *label = material_name ? strstr(src, "label:") : NULL;
    if (label) {
        printf("sourcevr-shader-gl: material=%s shader=%u %.*s\n", material_name, shader, (int)strcspn(label, "\r\n"), label);
        fflush(stdout);
    }
    char match[256] = {0};
    if (colon) snprintf(match, sizeof match, "%.*s", (int)(colon - spec), spec);
    int neutral_detail = colon && !strcmp(colon + 1, "neutral-detail");
    int fixed_detail_uv = colon && !strcmp(colon + 1, "fixed-detail-uv");
    int no_gamma = colon && !strcmp(colon + 1, "no-gamma");
    const char *marker = no_gamma ? "gl_FragData[0].xyz = mix( gl_FragData[0].xyz, sRGBFragData, flSRGBWrite );" :
                         neutral_detail || fixed_detail_uv ? "r1 = texture( sampler2, oT1.xy );" : "gl_FragData[0] = r0;";
    char *hit = colon && *match && strstr(src, match) ? strstr(src, marker) : NULL;
    if (hit) {
        const char *mode = colon + 1;
        const char *repl = no_gamma ? "/* diagnostic: software gamma bypassed */" :
                           neutral_detail ? "r1 = vec4(0.5);" :
                           fixed_detail_uv ? "r1 = texture(sampler2, vec2(0.25));" :
                           !strcmp(mode, "tex") ? "gl_FragData[0] = vec4(texture(sampler0, oT0.xy).rgb, 1.0);" :
                           !strcmp(mode, "light") ? "gl_FragData[0] = vec4(oT2.xyz, 1.0);" :
                           "gl_FragData[0] = vec4(texture(sampler2, oT1.xy).rgb, 1.0);";
        size_t pre = (size_t)(hit - src), post = strlen(hit + strlen(marker));
        char *out = malloc(pre + strlen(repl) + post + 1);
        memcpy(out, src, pre); strcpy(out + pre, repl); strcat(out, hit + strlen(marker));
        printf("quest-gl-shader-debug: patched shader %u (%s)\n", shader, mode); fflush(stdout);
        const char *one[1] = {out};
        k_shader_source(shader, 1, one, NULL);
        free(out);
    } else {
        k_shader_source(shader, count, strings, lengths);
    }
    free(src);
}

static void *draw_trace(const char *name) {
    if ((getenv("QXR_GL_SHADER_DEBUG") || getenv("QXR_SOURCEVR_SHADER_PROBE")) && up_gpa && !strcmp(name, "glShaderSource")) {
        if (!k_shader_source) *(void **)&k_shader_source = up_gpa("glShaderSource");
        return k_shader_source ? (void *)t_shader_source : NULL;
    }
    int store = depth_store_on();
    if ((!getenv("QXR_GL_DRAW_TRACE") && !getenv("QXR_SOURCEVR_SHADER_PROBE") && !capture_dir() && !store) || !up_gpa) return NULL;
#define DT(slot, wrapper, n) if (!strcmp(name, n)) { if (!slot) *(void **)&slot = up_gpa(n); return slot ? (void *)wrapper : NULL; }
    DT(k_draw_arrays, t_draw_arrays, "glDrawArrays")
    DT(k_draw_elements, t_draw_elements, "glDrawElements")
    DT(k_draw_range, t_draw_range, "glDrawRangeElements")
    DT(k_draw_bv, t_draw_bv, "glDrawElementsBaseVertexEXT")
    DT(k_draw_bv, t_draw_bv, "glDrawElementsBaseVertexOES")
    DT(k_draw_bv, t_draw_bv, "glDrawElementsBaseVertex")
    DT(k_draw_range_bv, t_draw_range_bv, "glDrawRangeElementsBaseVertexEXT")
    DT(k_draw_range_bv, t_draw_range_bv, "glDrawRangeElementsBaseVertexOES")
    DT(k_draw_range_bv, t_draw_range_bv, "glDrawRangeElementsBaseVertex")
    DT(k_draw_inst, t_draw_inst, "glDrawElementsInstanced")
    // QXR_CAPTURE_HOOKS: comma list of glBindFramebuffer-style names to log
    // (default all of them).
    const char *hooks = getenv("QXR_CAPTURE_HOOKS");
    int detail = capture_dir() && getenv("QXR_CAPTURE_DETAIL") && (!hooks || strstr(hooks, name));
    if (store || detail) {
        DT(k_bind_fb, t_bind_fb, "glBindFramebuffer")
        DT(k_blit_fb, t_blit_fb, "glBlitFramebuffer")
        DT(k_invalidate, t_invalidate, "glInvalidateFramebuffer")
        DT(k_invalidate, t_invalidate, "glDiscardFramebufferEXT")
    }
    if (detail) {
        DT(k_fb_tex2d, t_fb_tex2d, "glFramebufferTexture2D")
        DT(k_fb_layer, t_fb_layer, "glFramebufferTextureLayer")
        DT(k_fb_rb, t_fb_rb, "glFramebufferRenderbuffer")
        DT(k_clear, t_clear, "glClear")
    }
#undef DT
    return NULL;
}

// QXR_GL_FORCE_BASE_MIP=1 (diagnostic): drop mipmapped minification so every
// draw samples level 0, as a full-resolution headset view mostly does. Lets a
// 640x720 offscreen run show a defect confined to a texture's largest level.
static void (*k_sampler_parameteri)(unsigned, unsigned, int);
static int force_base_mip(void) {
    const char *on = getenv("QXR_GL_FORCE_BASE_MIP");
    return on && on[0] == '1';
}
static int base_mip_filter(unsigned pname, int value) {
    if (pname != 0x2801 /* MIN_FILTER */) return value;
    if (value == 0x2700 || value == 0x2702) return 0x2600;  // *_MIPMAP_* -> NEAREST
    if (value == 0x2701 || value == 0x2703) return 0x2601;  // *_MIPMAP_* -> LINEAR
    return value;
}
// Border clamping. ToGL maps D3DTADDRESS_BORDER to GL_CLAMP_TO_BORDER without
// checking for GL_OES/EXT_texture_border_clamp, which ANGLE Metal lacks. ANGLE
// rejects the call and the texture keeps GL_REPEAT, so the flashlight cookie
// tiles across the view. Use GL_CLAMP_TO_EDGE instead: the cookie and Source's
// other border-clamped textures have black edges, matching the black border.
// QXR_GL_BORDER_CLAMP_FIX=0 disables this.
static void (*k_tex_parameterf)(unsigned, unsigned, float);
static void (*k_sampler_parameterf)(unsigned, unsigned, float);
static unsigned long border_mapped;
static int border_clamp_fix(void) {
    // Decided once ANGLE's extension string is readable (a context is current);
    // before that, assume the extension is missing.
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("QXR_GL_BORDER_CLAMP_FIX");
        if (v && v[0] == '0') return on = 0;
        const char *ext = angle_get_string ? angle_get_string(GL_EXTENSIONS) : NULL;
        if (!ext) return 1;
        on = !has_word(ext, "GL_OES_texture_border_clamp") && !has_word(ext, "GL_EXT_texture_border_clamp");
    }
    return on;
}
static int wrap_value(unsigned pname, int value) {
    if ((pname != 0x2802 && pname != 0x2803 && pname != 0x8072) /* WRAP_S/T/R */ ||
        value != 0x812D /* CLAMP_TO_BORDER */ || !border_clamp_fix()) return value;
    if (border_mapped++ == 0) {
        printf("quest-gl: GL_CLAMP_TO_BORDER is unsupported; using GL_CLAMP_TO_EDGE\n"); fflush(stdout);
    }
    return 0x812F /* CLAMP_TO_EDGE */;
}
static void f_tex_parameteri(unsigned t, unsigned pname, int value) {
    value = wrap_value(pname, value);
    k_tex_parameteri(t, pname, force_base_mip() ? base_mip_filter(pname, value) : value);
}
static void f_sampler_parameteri(unsigned sampler, unsigned pname, int value) {
    value = wrap_value(pname, value);
    k_sampler_parameteri(sampler, pname, force_base_mip() ? base_mip_filter(pname, value) : value);
}
static void f_tex_parameterf(unsigned t, unsigned pname, float value) {
    k_tex_parameterf(t, pname, (float)wrap_value(pname, (int)value));
}
static void f_sampler_parameterf(unsigned sampler, unsigned pname, float value) {
    k_sampler_parameterf(sampler, pname, (float)wrap_value(pname, (int)value));
}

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
        *(void **)&k_sampler_parameteri = up_gpa("glSamplerParameteri");
        *(void **)&k_tex_parameterf = up_gpa("glTexParameterf");
        *(void **)&k_sampler_parameterf = up_gpa("glSamplerParameterf");
        *(void **)&k_compile = up_gpa("glCompileShader");
        *(void **)&k_link = up_gpa("glLinkProgram");
        if (gles) {
            *(void **)&a_get_integerv = dlsym(gles, "glGetIntegerv");
            *(void **)&a_get_tex_parameteriv = dlsym(gles, "glGetTexParameteriv");
            *(void **)&a_tex_sub_image_2d = dlsym(gles, "glTexSubImage2D");
            *(void **)&a_finish = dlsym(gles, "glFinish");
            *(void **)&a_get_shaderiv = dlsym(gles, "glGetShaderiv");
            *(void **)&a_get_shader_log = dlsym(gles, "glGetShaderInfoLog");
            *(void **)&a_get_programiv = dlsym(gles, "glGetProgramiv");
            *(void **)&a_get_program_log = dlsym(gles, "glGetProgramInfoLog");
        }
    }
    if (force_base_mip() || border_clamp_fix()) {
        if (!strcmp(name, "glTexParameteri") && k_tex_parameteri) return (void *)f_tex_parameteri;
        if (!strcmp(name, "glSamplerParameteri") && k_sampler_parameteri) return (void *)f_sampler_parameteri;
    }
    if (border_clamp_fix()) {
        if (!strcmp(name, "glTexParameterf") && k_tex_parameterf) return (void *)f_tex_parameterf;
        if (!strcmp(name, "glSamplerParameterf") && k_sampler_parameterf) return (void *)f_sampler_parameterf;
    }
    // The RGB8 fix is always on; the other wrappers only log, so only probe.
    if (!strcmp(name, "glTexImage2D") && k_ti2) return (void *)p_ti2;
    if (!strcmp(name, "glTexImage3D") && k_ti3) return (void *)p_ti3;
    if (!probing() && !upload_log() && !split_uploads()) return NULL;
    if (!strcmp(name, "glTexSubImage3D") && k_tsi3) return (void *)p_tsi3;
    if (probing() && !strcmp(name, "glCompileShader") && k_compile && a_get_shaderiv) return (void *)p_compile;
    if (probing() && !strcmp(name, "glLinkProgram") && k_link && a_get_programiv) return (void *)p_link;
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
    void *traced = draw_trace(name);
    if (traced) return traced;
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
        upload_current_context = (void *(*)(void))klepton("eglGetCurrentContext");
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
