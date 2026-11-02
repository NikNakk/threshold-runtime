// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
#include "klepton.h"
#include "kl_target.h"
#include "kl_driver.h"
#include "kl_fault.h"
#include "openbrush_probe.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

static void configure_tracking(const char *target) {
    static int configured;
    if (configured) return;
    // Open Brush's matched-port override only; other apps keep their own policy.
    if (strcmp(target, "openbrush")) { configured = 1; return; }
    kl_image *image = kl_find_image("libUnityOpenXR.so");
    if (!image) return;
    void (*set_allow_recentering)(_Bool, float) = kl_sym(image, "NativeConfig_SetAllowRecentering");
    if (!set_allow_recentering) return;
    // Match the native Open Brush port: let Monado's STAGE origin move instead
    // of Unity replacing it with a LOCAL space after a runtime stage reset.
    // The override is for the matched diagnostic control, not other APKs.
    const char *control = getenv("QXR_APP_ALLOW_RECENTERING");
    _Bool allow = control && control[0] == '1';
    set_allow_recentering(allow, 1.5f);
    configured = 1;
    printf("quest-app: Unity allow_recentering=%d (Monado owns stage origin)\n", allow);
    fflush(stdout);
}

static double monotonic_seconds(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static void phase(const char *name) {
    printf("quest-app: phase=%s\n", name ? name : "none");
    fflush(stdout);
}

int qxr_unity_app(const char *name, const char *root, const char *apk, const char *userdata) {
    if (!name[0] || strchr(name, '/') || root[0] != '/' || apk[0] != '/' || userdata[0] != '/') return 2;
    char profile[128];
    if (snprintf(profile, sizeof(profile), "quest-%s", name) >= (int)sizeof(profile)) return 2;
    char libdir[2048], assets[2048], crash[2048];
    if (snprintf(libdir, sizeof(libdir), "%s/lib/arm64-v8a", root) >= (int)sizeof(libdir) ||
        snprintf(assets, sizeof(assets), "%s/assets", root) >= (int)sizeof(assets) ||
        snprintf(crash, sizeof(crash), "%s/crash.log", userdata) >= (int)sizeof(crash)) return 2;
    setenv("KL_FILES_DIR", userdata, 1);
    setenv("KL_TARGET", name, 1);
    // Never enter permissive stubs while evaluating an app's real requirements.
    setenv("KL_PERMISSIVE", "0", 1);
    // Keep Open Brush's established profile key; other apps get their own.
    kl_target target = {.name = name, .tree = root, .apk = apk, .assets = assets,
        .libdir = libdir, .entry_lib = "libmain",
        .userdata = strcmp(name, "openbrush") ? profile : "quest-openbrush-mvp", .obb = "obb", .kind = KL_GUEST_UNITY};
    kl_target_apply_host(&target, NULL);
    kl_thread_init();
    kl_fault_set_crash_path(crash);
    kl_fault_install();
    kl_driver_init(&target, libdir, KL_SLINK_SHELL);
    kl_driver_set_phase_hook(phase);
    kl_driver_set_alarm(20);
    if (kl_driver_boot(stdout)) {
        fprintf(stderr, "quest-app: boot failed: %s\n", kl_driver_error());
        return 1;
    }
    phase("Android Unity boot complete");
    if (kl_driver_lifecycle_begin(stdout)) {
        fprintf(stderr, "quest-app: lifecycle failed: %s\n", kl_driver_error());
        return 1;
    }
    const char *frame_text = getenv("QXR_APP_FRAMES");
    char *end = NULL;
    long frame_count = frame_text ? strtol(frame_text, &end, 10) : 600;
    if (frame_count < 1 || frame_count > 36000 || (frame_text && (!*frame_text || *end))) return 2;
    const char *seconds_text = getenv("QXR_APP_SECONDS");
    long duration = seconds_text ? strtol(seconds_text, &end, 10) : 0;
    if (duration < 0 || duration > 300 || (seconds_text && (!*seconds_text || *end))) return 2;
    double start = monotonic_seconds();
    if (start < 0) return 1;
    for (long i = 0; i < frame_count; i++) {
        if (duration && monotonic_seconds() - start >= duration) {
            printf("quest-app: interactive duration elapsed seconds=%ld callbacks=%ld\n", duration, i);
            fflush(stdout);
            break;
        }
        alarm(20);
        configure_tracking(name);
        int result = kl_driver_frame();
        alarm(0);
        if (result < 0) return 1;
        if (i < 3 || i % 60 == 0 || i + 1 == frame_count) {
            qxr_openbrush_snapshot(i);
            printf("quest-app: Unity frame callback=%ld result=%d\n", i, result);
            fflush(stdout);
        }
    }
    // Unity callbacks alone do not prove OpenXR frames reached Monado.
    phase("bounded Unity startup probe finished; XR pixels unverified");
    return 0;
}
