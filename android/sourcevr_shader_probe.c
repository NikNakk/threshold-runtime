// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Opt-in SourceVR 0.1.28 shader-selection diagnostic. Observe the guest's
// IShader calls using private vtable copies; never change material values.
// SDK interface references: ValveSoftware/source-sdk-2013, public/materialsystem/
// IShader.h and imaterialvar.h. Android C++ calls here have no variadic arguments.
#include "klepton.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

extern void *klb_dlsym(void *, const char *);
extern FILE *klb_fopen(const char *, const char *);
static void *(*factory)(const char *, int *);
enum { MAX_SHADERS = 32, MAX_MATERIALS = 256, VTABLE_SLOTS = 64 };
static struct shader {
    void *object;
    void **original;
    void *table[VTABLE_SLOTS + 2];
    const char *name;
} shaders[MAX_SHADERS];
static unsigned n_shaders;
static struct material {
    void **params;
    char name[256];
    unsigned draws;
    unsigned dynamic_draws;
} materials[MAX_MATERIALS];
static unsigned n_materials;
static _Thread_local const char *drawing_material;

const char *qxr_sourcevr_shader_material(void) { return drawing_material; }

static struct shader *find_shader(void *object) {
    for (unsigned i = 0; i < n_shaders; i++)
        if (shaders[i].object == object) return &shaders[i];
    abort();
}

static struct material *material(void **params, const char *name) {
    int wanted = name && !strstr(name, "vgui/") &&
        (strstr(name, "hand") || strstr(name, "glove") || strstr(name, "civvies") || strstr(name, "player_alt"));
    struct material *m = NULL;
    for (unsigned i = 0; i < n_materials; i++)
        if (materials[i].params == params) { m = &materials[i]; break; }
    if (!name) return m && m->name[0] ? m : NULL;
    if (!wanted) { if (m) m->name[0] = 0; return NULL; }
    if (!m) {
        if (n_materials == MAX_MATERIALS) return NULL;
        m = &materials[n_materials++];
    }
    if (strcmp(m->name, name)) { m->draws = 0; m->dynamic_draws = 0; }
    m->params = params;
    snprintf(m->name, sizeof m->name, "%s", name);
    return m;
}

static void report(struct shader *s, void **params, struct material *m, const char *stage) {
    if (!m) return;
    int n = ((int (*)(void *))s->original[2])(s->object);
    printf("sourcevr-shader: stage=%s material=%s shader=%s params=%d\n", stage, m->name, s->name, n);
    if (n < 0 || n > 512) return;
    for (int i = 0; i < n; i++) {
        const char *name = ((const char *(*)(void *, int))s->original[6])(s->object, i);
        if (!name || !(strcasestr(name, "phong") || strcasestr(name, "bump") ||
                       strcasestr(name, "detail") || !strcasecmp(name, "$basetexture"))) continue;
        void *v = params[i];
        if (!v) continue;
        void **vt = *(void ***)v;
        const char *value = ((const char *(*)(void *))vt[6])(v); // IMaterialVar::GetStringValue
        printf("sourcevr-shader-param: %s index=%d name=%s string=%s\n",
               stage, i, name, value ? value : "(null)");
    }
    fflush(stdout);
}

static const char *fallback(void *self, void **params) {
    struct shader *s = find_shader(self);
    const char *out = ((const char *(*)(void *, void **))s->original[1])(self, params);
    struct material *m = material(params, NULL);
    if (m) { report(s, params, m, "fallback");
             printf("sourcevr-shader-fallback: material=%s shader=%s -> %s\n", m->name, s->name, out ? out : "(none)"); }
    return out;
}

static void init_params(void *self, void **params, const char *name) {
    struct shader *s = find_shader(self);
    struct material *m = material(params, name);
    report(s, params, m, "params-before");
    ((void (*)(void *, void **, const char *))s->original[3])(self, params, name);
    report(s, params, m, "params-after");
}

static void init_instance(void *self, void **params, void *init, const char *name, const char *group) {
    struct shader *s = find_shader(self);
    struct material *m = material(params, name);
    report(s, params, m, "textures-before");
    ((void (*)(void *, void **, void *, const char *, const char *))s->original[4])(self, params, init, name, group);
    report(s, params, m, "textures-after");
}

static void draw(void *self, void **params, int flags, void *shadow, void *api, int compression, void **context) {
    struct shader *s = find_shader(self);
    struct material *m = material(params, NULL);
    // Queued rendering can supply a different parameter-array address. Match
    // its base-texture name as well instead of losing the dynamic draw.
    if (!m && params[6]) {
        void **vt = *(void ***)params[6];
        const char *base = ((const char *(*)(void *))vt[6])(params[6]);
        if (base) m = material(params, base);
    }
    if (m && m->draws++ < 4) report(s, params, m, shadow ? "snapshot" : "draw");
    const char *saved = drawing_material;
    const char *base = NULL;
    if (params[6]) {
        void **vt = *(void ***)params[6];
        base = ((const char *(*)(void *))vt[6])(params[6]);
    }
    drawing_material = m ? m->name : base;
    ((void (*)(void *, void **, int, void *, void *, int, void **))s->original[5])(
        self, params, flags, shadow, api, compression, context);
    if (m && api && m->dynamic_draws++ < 2) {
        extern void qxr_sourcevr_shader_draw_report(const char *);
        report(s, params, m, "dynamic-draw");
        qxr_sourcevr_shader_draw_report(m->name);
    }
    drawing_material = saved;
}

static void *create_interface(const char *name, int *status) {
    void *dll = factory(name, status);
    if (!dll || strcmp(name, "ShaderDLL004") || n_shaders) return dll;
    void **vt = *(void ***)dll;
    int count = ((int (*)(void *))vt[2])(dll);
    printf("sourcevr-shader: ShaderDLL004 shader-count=%d\n", count);
    if (count < 1 || count > 1024) return dll;
    for (int i = 0; i < count && n_shaders < MAX_SHADERS; i++) {
        void *object = ((void *(*)(void *, int))vt[3])(dll, i);
        if (!object) continue;
        void **orig = *(void ***)object;
        const char *shader_name = ((const char *(*)(void *))orig[0])(object);
        if (!shader_name || !(strstr(shader_name, "VertexLitGeneric") || strstr(shader_name, "UnlitGeneric"))) continue;
        struct shader *s = &shaders[n_shaders++];
        s->object = object; s->original = orig; s->name = shader_name;
        // Preserve RTTI and the implementation's additional virtual methods.
        memcpy(s->table, orig - 2, sizeof s->table);
        void **copy = s->table + 2;
        copy[1] = (void *)fallback; copy[3] = (void *)init_params;
        copy[4] = (void *)init_instance; copy[5] = (void *)draw;
        *(void ***)object = copy;
        printf("sourcevr-shader: observing %s\n", shader_name);
    }
    fflush(stdout);
    return dll;
}

static void *probe_dlsym(void *handle, const char *name) {
    void *fn = klb_dlsym(handle, name);
    if (fn && name && !strcmp(name, "CreateInterface") &&
        handle == (void *)kl_find_image("libstdshader_dx9.so")) {
        factory = (void *(*)(const char *, int *))fn;
        return (void *)create_interface;
    }
    return fn;
}

static FILE *probe_fopen(const char *path, const char *mode) {
    FILE *f = klb_fopen(path, mode);
    if (f && path && strstr(path, "player_alt.vmt"))
        printf("sourcevr-material-file: %s\n", path);
    if (f && path && strstr(path, ".vcs") &&
        (strstr(path, "vertexlit_and_unlit_generic") || strstr(path, "skin_ps"))) {
        uint32_t h[7];
        FILE *host = kl_host_file(f);
        if (host && pread(fileno(host), h, sizeof h, 0) == sizeof h)
            printf("sourcevr-shader-file: %s version=%u combos=%u dynamic=%u static-records=%u\n",
                   path, h[0], h[1], h[2], h[5]);
        fflush(stdout);
    }
    return f;
}

void *qxr_sourcevr_shader_probe_lookup(const char *name) {
    const char *on = getenv("QXR_SOURCEVR_SHADER_PROBE");
    if (!on || strcmp(on, "1")) return NULL;
    if (!strcmp(name, "dlsym")) return (void *)probe_dlsym;
    if (!strcmp(name, "fopen") || !strcmp(name, "fopen64")) return (void *)probe_fopen;
    return NULL;
}
