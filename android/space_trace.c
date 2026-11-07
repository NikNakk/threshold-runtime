// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Opt-in reference-space diagnostics. Calls and returned data stay unchanged.
#include "space_trace.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static PFN_xrCreateReferenceSpace create_space;
static PFN_xrPollEvent poll_event;
static PFN_xrEndFrame end_frame;
static PFN_xrLocateViews locate_views;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_uint frames;
static atomic_uint locations;
static XrSession injected_session;

// Sample interval for view and frame lines (QXR_TRACE_EVERY, default 300).
static unsigned trace_every(void) {
    static atomic_uint every;
    unsigned value = atomic_load(&every);
    if (!value) {
        const char *text = getenv("QXR_TRACE_EVERY");
        long parsed = text ? strtol(text, NULL, 10) : 0;
        value = parsed > 0 && parsed <= 100000 ? (unsigned)parsed : 300;
        atomic_store(&every, value);
    }
    return value;
}

static XrResult XRAPI_CALL trace_views(XrSession session, const XrViewLocateInfo *info,
                                      XrViewState *state, uint32_t capacity, uint32_t *count, XrView *views) {
    XrResult result = locate_views(session, info, state, capacity, count, views);
    unsigned sample = atomic_fetch_add(&locations, 1);
    unsigned every = trace_every();
    if (result == XR_SUCCESS && info && count && *count && capacity && views &&
        (sample < 3 || sample % every == 0)) {
        const XrPosef *pose = &views[0].pose;
        fprintf(stderr, "quest-space: views=%u space=%p position=%.4f,%.4f,%.4f orientation=%.4f,%.4f,%.4f,%.4f\n",
                sample, (void *)info->space, pose->position.x, pose->position.y, pose->position.z,
                pose->orientation.x, pose->orientation.y, pose->orientation.z, pose->orientation.w);
        for (uint32_t eye = 0; eye < *count && eye < 2; eye++)
            fprintf(stderr, "quest-space: views=%u eye=%u fov=%.4f,%.4f,%.4f,%.4f orientation=%.4f,%.4f,%.4f,%.4f\n",
                    sample, eye, views[eye].fov.angleLeft, views[eye].fov.angleRight, views[eye].fov.angleUp,
                    views[eye].fov.angleDown, views[eye].pose.orientation.x, views[eye].pose.orientation.y,
                    views[eye].pose.orientation.z, views[eye].pose.orientation.w);
    }
    return result;
}

// QXR_FAKE_FOV=psvr2 (diagnostic): report Monado's PS VR2 per-eye angles from
// xrLocateViews on any runtime, so headset-only projection effects reproduce
// offscreen. The left eye is 61.5 out / 43.5 in / 53 up / 53 down; the right
// eye mirrors it.
static PFN_xrLocateViews fake_locate;
static XrResult XRAPI_CALL fake_fov_views(XrSession session, const XrViewLocateInfo *info, XrViewState *state,
                                         uint32_t capacity, uint32_t *count, XrView *views) {
    XrResult result = fake_locate(session, info, state, capacity, count, views);
    if (result == XR_SUCCESS && count && views && capacity >= 2 && *count >= 2) {
        const float d = 3.14159265f / 180.0f;
        views[0].fov = (XrFovf){-61.5f * d, 43.5f * d, 53.0f * d, -53.0f * d};
        views[1].fov = (XrFovf){-43.5f * d, 61.5f * d, 53.0f * d, -53.0f * d};
    }
    return result;
}

static XrResult XRAPI_CALL trace_create(XrSession session, const XrReferenceSpaceCreateInfo *info, XrSpace *space) {
    XrResult result = create_space(session, info, space);
    if (result == XR_SUCCESS) injected_session = session;
    fprintf(stderr, "quest-space: create session=%p type=%d space=%p result=%d\n", (void *)session,
            info ? (int)info->referenceSpaceType : -1, result == XR_SUCCESS && space ? (void *)*space : NULL, result);
    return result;
}

// QXR_INJECT_RECENTER=<seconds> (diagnostic): once, that long after the first
// poll, deliver a LOCAL reference-space change with poseValid=false -- what the
// PS VR2 service sends at startup -- so its handling reproduces offscreen.
static XrResult XRAPI_CALL trace_poll(XrInstance instance, XrEventDataBuffer *event) {
    static double start;
    static int injected;
    const char *inject = getenv("QXR_INJECT_RECENTER");
    if (inject && !injected && event && injected_session) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double t = now.tv_sec + now.tv_nsec / 1e9;
        if (!start) start = t;
        if (t - start >= atof(inject)) {
            injected = 1;
            XrEventDataReferenceSpaceChangePending *change = (void *)event;
            memset(change, 0, sizeof *change);
            change->type = XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING;
            change->session = injected_session;
            change->referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
            change->poseValid = XR_FALSE;
            fprintf(stderr, "quest-space: injected LOCAL change poseValid=false\n");
            return XR_SUCCESS;
        }
    }
    XrResult result = poll_event(instance, event);
    if (result == XR_SUCCESS && event && event->type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
        const XrEventDataReferenceSpaceChangePending *change = (const void *)event;
        fprintf(stderr, "quest-space: change session=%p type=%d time=%lld valid=%u\n", (void *)change->session,
                (int)change->referenceSpaceType, (long long)change->changeTime, change->poseValid);
    }
    return result;
}

static XrResult XRAPI_CALL trace_end(XrSession session, const XrFrameEndInfo *info) {
    unsigned frame = atomic_fetch_add(&frames, 1);
    if (info && info->layers && (frame < 3 || frame % trace_every() == 0)) {
        for (unsigned i = 0; i < info->layerCount && i < 4; i++) {
            const XrCompositionLayerBaseHeader *layer = info->layers[i];
            if (layer) fprintf(stderr, "quest-space: frame=%u layer=%u type=%d space=%p\n", frame, i, (int)layer->type, (void *)layer->space);
        }
    }
    return end_frame(session, info);
}

PFN_xrVoidFunction qxr_trace_space_proc(const char *name, PFN_xrVoidFunction function) {
    const char *fake = getenv("QXR_FAKE_FOV");
    if (function && fake && !strcmp(fake, "psvr2") && !strcmp(name, "xrLocateViews")) {
        pthread_mutex_lock(&lock);
        if (!fake_locate) fake_locate = (PFN_xrLocateViews)function;
        if ((PFN_xrVoidFunction)fake_locate == function) function = (PFN_xrVoidFunction)fake_fov_views;
        pthread_mutex_unlock(&lock);
    }
    const char *enabled = getenv("QXR_TRACE_SPACES");
    int inject = getenv("QXR_INJECT_RECENTER") != NULL;
    if (!function || ((!enabled || strcmp(enabled, "1")) && !inject)) return function;
    if (inject && (!enabled || strcmp(enabled, "1")) &&
        strcmp(name, "xrPollEvent") && strcmp(name, "xrCreateReferenceSpace")) return function;
    pthread_mutex_lock(&lock);
    // If a host returns instance-specific addresses, retain native dispatch
    // rather than routing a new instance through another instance's function.
#define TRACE(n, slot, fn) if (!strcmp(name, n)) { \
    if (!slot) slot = (void *)function; \
    if ((PFN_xrVoidFunction)slot == function) function = (PFN_xrVoidFunction)fn; }
    TRACE("xrCreateReferenceSpace", create_space, trace_create)
    TRACE("xrPollEvent", poll_event, trace_poll)
    TRACE("xrEndFrame", end_frame, trace_end)
    TRACE("xrLocateViews", locate_views, trace_views)
#undef TRACE
    pthread_mutex_unlock(&lock);
    return function;
}
