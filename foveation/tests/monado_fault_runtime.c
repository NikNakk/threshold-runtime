// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Test-only loader shim. Production runtime/bridge have no fault-injection flags.
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/XR_MNDX_foveation_metal.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <inttypes.h>
static PFN_xrGetInstanceProcAddr real_gipa;
static PFN_xrLookupFoveationMetalStateForExtentMNDX real_lookup;
static PFN_xrLookupFoveationMetalAngularStateMNDX real_angular;
static PFN_xrAcquireSwapchainImage real_acquire;
static unsigned lookups, acquisitions;
static PFN_xrUpdateSwapchainFB real_update;
static PFN_xrGetFoveationEyeTrackedStateMETA real_eye;
static uint64_t update_count, update_ns, lookup_ns, eye_count, eye_ns;
static uint64_t now_ns(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
static int profiling(void) { return getenv("TF_PROVIDER_PROFILE") != NULL; }
static XrResult XRAPI_CALL update(XrSwapchain swap, const XrSwapchainStateBaseHeaderFB *state) {
    uint64_t t = profiling() ? now_ns() : 0;
    XrResult result = real_update(swap, state);
    if (t) { ++update_count; update_ns += now_ns() - t; }
    return result;
}
static XrResult XRAPI_CALL eye(XrSession session, XrFoveationEyeTrackedStateMETA *state) {
    uint64_t t = profiling() ? now_ns() : 0;
    XrResult result = real_eye(session, state);
    if (t) { ++eye_count; eye_ns += now_ns() - t; }
    return result;
}
__attribute__((destructor)) static void report(void) {
    if (profiling()) fprintf(stderr, "TF_CPU updates=%" PRIu64 " update_ns=%" PRIu64 " lookups=%u lookup_ns=%" PRIu64 " eyes=%" PRIu64 " eye_ns=%" PRIu64 "\n",
                             update_count, update_ns, lookups, lookup_ns, eye_count, eye_ns);
}
static XrResult XRAPI_CALL acquire(XrSwapchain swap, const XrSwapchainImageAcquireInfo *info, uint32_t *index)
{
    XrResult result = real_acquire(swap, info, index);
    if (XR_SUCCEEDED(result)) ++acquisitions;
    return result;
}
static XrResult XRAPI_CALL lookup_impl(XrSwapchain swap, uint32_t view, uint32_t layer, uint32_t width, uint32_t height,
                                  XrFoveationMetalStateMNDX *state)
{
    const char *fault = getenv("TF_PROVIDER_FAULT");
    ++lookups;
    if (lookups == 3 && fault && *fault) {
        fprintf(stderr, "TF_FAULT inject=%s lookup=%u native_acquires=%u\n", fault, lookups, acquisitions);
        if (!strcmp(fault, "lookup-error")) return XR_ERROR_RUNTIME_FAILURE;
        XrResult result = real_lookup(swap, view, layer, width, height, state);
        if (XR_FAILED(result)) return result;
        state->rasterizationRateMap = NULL;
        if (!strcmp(fault, "disabled")) state->foveationEnabled = XR_FALSE;
        else if (!strcmp(fault, "invalid-map")) state->foveationEnabled = XR_TRUE;
        else return XR_ERROR_VALIDATION_FAILURE;
        return result;
    }
    if (lookups == 4 && fault && *fault)
        fprintf(stderr, "TF_FAULT recovered lookup=%u native_acquires=%u\n", lookups, acquisitions);
    return real_lookup(swap, view, layer, width, height, state);
}
static XrResult XRAPI_CALL lookup(XrSwapchain swap, uint32_t view, uint32_t layer, uint32_t width, uint32_t height,
                                  XrFoveationMetalStateMNDX *state) {
    uint64_t t = profiling() ? now_ns() : 0;
    XrResult result = lookup_impl(swap, view, layer, width, height, state);
    if (t) lookup_ns += now_ns() - t;
    return result;
}
static XrResult XRAPI_CALL angular(XrFoveationProfileFB profile,
    const XrFoveationMetalAngularLookupInfoMNDX *info, XrFoveationMetalStateMNDX *state) {
    const char *fault = getenv("TF_PROVIDER_FAULT");
    ++lookups;
    if (lookups == 3 && fault && *fault) {
        fprintf(stderr, "TF_FAULT inject=%s lookup=%u native_acquires=%u\n", fault, lookups, acquisitions);
        if (!strcmp(fault, "lookup-error")) return XR_ERROR_RUNTIME_FAILURE;
    }
    uint64_t t = profiling() ? now_ns() : 0;
    XrResult result = real_angular(profile, info, state);
    if (t) lookup_ns += now_ns() - t;
    if (lookups == 3 && fault && XR_SUCCEEDED(result)) {
        state->rasterizationRateMap = NULL;
        state->foveationEnabled = strcmp(fault, "disabled") ? XR_TRUE : XR_FALSE;
    }
    if (lookups == 4 && fault && *fault)
        fprintf(stderr, "TF_FAULT recovered lookup=%u native_acquires=%u\n", lookups, acquisitions);
    return result;
}
static XrResult XRAPI_CALL gipa(XrInstance instance, const char *name, PFN_xrVoidFunction *out)
{
    XrResult result = real_gipa(instance, name, out);
    if (XR_SUCCEEDED(result) && *out) {
        if (!strcmp(name, "xrLookupFoveationMetalAngularStateMNDX")) {
            real_angular = (PFN_xrLookupFoveationMetalAngularStateMNDX)*out;
            *out = (PFN_xrVoidFunction)angular;
        } else if (!strcmp(name, "xrLookupFoveationMetalStateForExtentMNDX")) {
            real_lookup = (PFN_xrLookupFoveationMetalStateForExtentMNDX)*out;
            *out = (PFN_xrVoidFunction)lookup;
        } else if (!strcmp(name, "xrUpdateSwapchainFB")) {
            real_update = (PFN_xrUpdateSwapchainFB)*out; *out = (PFN_xrVoidFunction)update;
        } else if (!strcmp(name, "xrGetFoveationEyeTrackedStateMETA")) {
            real_eye = (PFN_xrGetFoveationEyeTrackedStateMETA)*out; *out = (PFN_xrVoidFunction)eye;
        } else if (!strcmp(name, "xrAcquireSwapchainImage")) {
            real_acquire = (PFN_xrAcquireSwapchainImage)*out;
            *out = (PFN_xrVoidFunction)acquire;
        }
    }
    return result;
}
XRAPI_ATTR XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo *loader,
                                                               XrNegotiateRuntimeRequest *request)
{
    const char *path = getenv("TF_MONADO_REAL_RUNTIME");
    if (!path) return XR_ERROR_INITIALIZATION_FAILED;
    void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!library) { fprintf(stderr, "%s\n", dlerror()); return XR_ERROR_INITIALIZATION_FAILED; }
    PFN_xrNegotiateLoaderRuntimeInterface negotiate =
        (PFN_xrNegotiateLoaderRuntimeInterface)dlsym(library, "xrNegotiateLoaderRuntimeInterface");
    if (!negotiate) return XR_ERROR_INITIALIZATION_FAILED;
    XrResult result = negotiate(loader, request);
    if (XR_SUCCEEDED(result)) { real_gipa = request->getInstanceProcAddr; request->getInstanceProcAddr = gipa; }
    return result;
}
