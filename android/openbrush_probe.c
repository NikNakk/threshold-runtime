// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Opt-in, read-only IL2CPP property inspection on Unity's existing frame thread.
#include "klepton.h"
#include "openbrush_probe.h"
#include <stdio.h>
#include <stdlib.h>

static void *(*domain_get)(void);
static const void **(*domain_get_assemblies)(void *, size_t *);
static void *(*assembly_get_image)(const void *);
static void *(*class_from_name)(void *, const char *, const char *);
static void *(*class_get_field_from_name)(void *, const char *);
static void (*field_static_get_value)(void *, void *);
static void *(*class_get_method_from_name)(void *, const char *, int);
static void *(*runtime_invoke)(void *, void *, void **, void **);
static void *(*object_unbox)(void *);
static int initialized, enabled, metadata_ready;
static void *memory_class, *tutorial_class, *app_class;

static int initialize(void) {
    kl_image *image = kl_find_image("libil2cpp.so");
    if (!image) return 0;
#define BIND(n) *(void **)(&n) = kl_sym(image, "il2cpp_" #n); if (!n) return 0;
    BIND(domain_get) BIND(domain_get_assemblies) BIND(assembly_get_image) BIND(class_from_name)
    BIND(class_get_field_from_name) BIND(field_static_get_value) BIND(class_get_method_from_name)
    BIND(runtime_invoke) BIND(object_unbox)
#undef BIND
    size_t count = 0;
    const void **assemblies = domain_get_assemblies(domain_get(), &count);
    for (size_t i = 0; i < count; i++) {
        void *managed_image = assembly_get_image(assemblies[i]);
        if (!memory_class) memory_class = class_from_name(managed_image, "TiltBrush", "SketchMemoryScript");
        if (!tutorial_class) tutorial_class = class_from_name(managed_image, "TiltBrush", "TutorialManager");
        if (!app_class) app_class = class_from_name(managed_image, "TiltBrush", "App");
    }
    return memory_class && tutorial_class && app_class;
}

static int property(void *klass, const char *getter, int singleton, int *value) {
    if (!klass) return 0;
    void *self = NULL;
    if (singleton) {
        void *field = class_get_field_from_name(klass, "m_Instance");
        if (!field) return 0;
        field_static_get_value(field, &self);
        if (!self) return 0;
    }
    void *method = class_get_method_from_name(klass, getter, 0);
    if (!method) return 0;
    void *exception = NULL;
    void *result = runtime_invoke(method, self, NULL, &exception);
    if (exception || !result) return 0;
    void *data = object_unbox(result);
    if (!data) return 0;
    *value = *(int *)data;
    return 1;
}

void qxr_openbrush_snapshot(long callback) {
    if (!initialized) {
        initialized = 1;
        const char *option = getenv("QXR_APP_INSPECT");
        enabled = option && option[0] == '1';
    }
    if (!enabled) return;
    // Read the shipped Android plugin's policy; native Unity builds can differ.
    if (!metadata_ready) {
        kl_image *xr = kl_find_image("libUnityOpenXR.so");
        _Bool (*get_allow_recentering)(void) = xr ? kl_sym(xr, "NativeConfig_GetAllowRecentering") : NULL;
        if (get_allow_recentering) printf("quest-app-xr: allow_recentering=%d\n", get_allow_recentering());
    }
    if (!metadata_ready) metadata_ready = initialize();
    if (!metadata_ready) {
        printf("quest-app-state: callback=%ld unavailable=metadata\n", callback);
        fflush(stdout);
        return;
    }
    int strokes = -1, tutorial = -1, state = -1;
    int got_strokes = property(memory_class, "get_StrokeCount", 1, &strokes);
    int got_tutorial = property(tutorial_class, "get_IntroState", 1, &tutorial);
    int got_state = property(app_class, "get_CurrentState", 0, &state);
    printf("quest-app-state: callback=%ld strokes=%d tutorial=%d state=%d valid=%d%d%d\n",
           callback, strokes, tutorial, state, got_strokes, got_tutorial, got_state);
    fflush(stdout);
}
