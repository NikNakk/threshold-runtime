// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
/*
 * Lets games that only know Valve's Steam Frame controllers use Touch bindings, which the host
 * runtime maps to the real controllers (PS VR2 Sense in Monado's case).
 *
 * Bindings a game suggests for the Frame profile are suggested for the Touch profile instead, and
 * a hand that then uses Touch is reported as a Frame controller. A game that suggests Touch
 * bindings itself keeps them and nothing is translated.
 *
 * The Frame's A, B, X and Y are all on the right controller, and the left has a D-pad and View.
 * Games pair the two mirrored: A with D-pad down, B with D-pad left. Touch has two face buttons on
 * each side, so those become X and Y. The rest have no counterpart on the same hand and are left out.
 */
#include "frame_controller.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME "/interaction_profiles/valve/frame_controller_valve"
#define TOUCH "/interaction_profiles/oculus/touch_controller"
#define LEFT "/user/hand/left"
#define RIGHT "/user/hand/right"

static const struct { const char *frame, *touch; } both[] = {
    {"/input/trigger", "/input/trigger/value"}, {"/input/trigger/value", "/input/trigger/value"},
    {"/input/trigger/click", "/input/trigger/value"}, {"/input/trigger/touch", "/input/trigger/touch"},
    {"/input/squeeze", "/input/squeeze/value"}, {"/input/squeeze/value", "/input/squeeze/value"},
    {"/input/squeeze/click", "/input/squeeze/value"}, {"/input/squeeze/force", "/input/squeeze/value"},
    {"/input/thumbstick", "/input/thumbstick"}, {"/input/thumbstick/x", "/input/thumbstick/x"},
    {"/input/thumbstick/y", "/input/thumbstick/y"}, {"/input/thumbstick/click", "/input/thumbstick/click"},
    {"/input/thumbstick/touch", "/input/thumbstick/touch"}, {"/input/thumbrest/touch", "/input/thumbrest/touch"},
    {"/input/grip", "/input/grip/pose"}, {"/input/grip/pose", "/input/grip/pose"},
    {"/input/aim", "/input/aim/pose"}, {"/input/aim/pose", "/input/aim/pose"},
    {"/output/haptic", "/output/haptic"},
}, left[] = {
    {"/input/view/click", "/input/menu/click"}, {"/input/menu/click", "/input/menu/click"},
    {"/input/dpad_down/click", "/input/x/click"}, {"/input/dpad_down/touch", "/input/x/touch"},
    {"/input/dpad_left/click", "/input/y/click"}, {"/input/dpad_left/touch", "/input/y/touch"},
}, right[] = {
    {"/input/a/click", "/input/a/click"}, {"/input/a/touch", "/input/a/touch"},
    {"/input/b/click", "/input/b/click"}, {"/input/b/touch", "/input/b/touch"},
    {"/input/menu/click", "/input/system/click"}, {"/input/system/click", "/input/system/click"},
};

const char *qxr_frame_to_touch(const char *path, char *out, size_t size) {
    int is_left = !strncmp(path, LEFT "/", sizeof LEFT), is_right = !strncmp(path, RIGHT "/", sizeof RIGHT);
    if (!is_left && !is_right) return NULL;
    const char *hand = is_left ? LEFT : RIGHT, *rest = path + strlen(hand), *found = NULL;
    for (unsigned i = 0; !found && i < sizeof both / sizeof *both; i++)
        if (!strcmp(rest, both[i].frame)) found = both[i].touch;
    for (unsigned i = 0; !found && is_left && i < sizeof left / sizeof *left; i++)
        if (!strcmp(rest, left[i].frame)) found = left[i].touch;
    for (unsigned i = 0; !found && is_right && i < sizeof right / sizeof *right; i++)
        if (!strcmp(rest, right[i].frame)) found = right[i].touch;
    if (!found || (size_t)snprintf(out, size, "%s%s", hand, found) >= size) return NULL;
    return out;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    XrInstance instance;
    PFN_xrStringToPath to_path;
    PFN_xrPathToString to_string;
    PFN_xrSuggestInteractionProfileBindings suggest;
    PFN_xrGetCurrentInteractionProfile current;
    XrPath frame, touch;
    int translated, suggests_touch;
} state;

static XrResult XRAPI_CALL suggest(XrInstance instance, const XrInteractionProfileSuggestedBinding *info) {
    if (!info || instance != state.instance) return state.suggest(instance, info);
    pthread_mutex_lock(&lock);
    if (info->interactionProfile == state.touch) state.suggests_touch = 1;
    int translate = info->interactionProfile == state.frame && !state.suggests_touch;
    pthread_mutex_unlock(&lock);
    if (!translate || !info->countSuggestedBindings || !info->suggestedBindings) return state.suggest(instance, info);
    XrActionSuggestedBinding *bindings = calloc(info->countSuggestedBindings, sizeof *bindings);
    if (!bindings) return XR_ERROR_OUT_OF_MEMORY;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < info->countSuggestedBindings; i++) {
        char path[XR_MAX_PATH_LENGTH], touch[XR_MAX_PATH_LENGTH];
        uint32_t length = 0;
        XrPath mapped;
        if (XR_FAILED(state.to_string(instance, info->suggestedBindings[i].binding, sizeof path, &length, path))) continue;
        if (!qxr_frame_to_touch(path, touch, sizeof touch) || XR_FAILED(state.to_path(instance, touch, &mapped))) {
            printf("frame-controller: no Touch input for %s\n", path);
            continue;
        }
        if (getenv("QXR_TRACE_INPUT")) printf("frame-controller: %s -> %s\n", path, touch);
        bindings[kept].action = info->suggestedBindings[i].action;
        bindings[kept++].binding = mapped;
    }
    XrInteractionProfileSuggestedBinding native = *info;
    native.interactionProfile = state.touch;
    native.countSuggestedBindings = kept;
    native.suggestedBindings = bindings;
    XrResult result = kept ? state.suggest(instance, &native) : XR_ERROR_PATH_UNSUPPORTED;
    free(bindings);
    printf("frame-controller: %u of %u Steam Frame bindings use Touch inputs, result %d\n", kept,
           info->countSuggestedBindings, result);
    fflush(stdout);
    if (XR_SUCCEEDED(result)) {
        pthread_mutex_lock(&lock);
        state.translated = 1;
        pthread_mutex_unlock(&lock);
    }
    return result;
}

static XrResult XRAPI_CALL current(XrSession session, XrPath user, XrInteractionProfileState *out) {
    XrResult result = state.current(session, user, out);
    pthread_mutex_lock(&lock);
    if (XR_SUCCEEDED(result) && state.translated && !state.suggests_touch && out->interactionProfile == state.touch)
        out->interactionProfile = state.frame;
    pthread_mutex_unlock(&lock);
    return result;
}

void qxr_frame_controller_forget(XrInstance instance) {
    pthread_mutex_lock(&lock);
    if (state.instance == instance) {
        state.instance = XR_NULL_HANDLE;
        state.translated = state.suggests_touch = 0;
    }
    pthread_mutex_unlock(&lock);
}

PFN_xrVoidFunction qxr_frame_controller_proc(PFN_xrGetInstanceProcAddr host, XrInstance instance,
                                             const char *name, PFN_xrVoidFunction function) {
    int is_suggest = !strcmp(name, "xrSuggestInteractionProfileBindings");
    if (!function || (!is_suggest && strcmp(name, "xrGetCurrentInteractionProfile"))) return function;
    pthread_mutex_lock(&lock);
    if (state.instance != instance) {
        memset(&state, 0, sizeof state);
        PFN_xrVoidFunction fn[4] = {0};
        const char *names[4] = {"xrStringToPath", "xrPathToString", "xrSuggestInteractionProfileBindings",
                                "xrGetCurrentInteractionProfile"};
        int ok = 1;
        for (int i = 0; i < 4; i++) ok = ok && XR_SUCCEEDED(host(instance, names[i], &fn[i])) && fn[i];
        state.to_path = (PFN_xrStringToPath)fn[0];
        state.to_string = (PFN_xrPathToString)fn[1];
        state.suggest = (PFN_xrSuggestInteractionProfileBindings)fn[2];
        state.current = (PFN_xrGetCurrentInteractionProfile)fn[3];
        if (ok && XR_SUCCEEDED(state.to_path(instance, FRAME, &state.frame)) &&
            XR_SUCCEEDED(state.to_path(instance, TOUCH, &state.touch))) state.instance = instance;
    }
    if (state.instance == instance)
        function = is_suggest ? (PFN_xrVoidFunction)suggest : (PFN_xrVoidFunction)current;
    pthread_mutex_unlock(&lock);
    return function;
}
