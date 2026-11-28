// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// A NativeActivity app (SourceVR's liblauncher) through Klepton's native door.
// The guest owns its frame loop; this turns the activity looper for a set time
// (or until Ctrl-C) and reports. The engine environment comes from <root>/quest-env, which
// prepare-sourcevr.py writes in place of the app's Java launcher.
#include "klepton.h"
#include "kl_target.h"
#include "kl_driver.h"
#include "kl_fault.h"
#include "apk_assets.h"
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>

// Set by SIGINT/SIGTERM so an unlimited run still stops the looper and reports.
static volatile int g_quit;  // int, as kl_driver_pump expects; sig_atomic_t is int here
static void request_quit(int sig) { (void)sig; g_quit = 1; }

static void phase(const char *name) {
    printf("quest-app: phase=%s\n", name ? name : "none");
    fflush(stdout);
}

// KEY=VALUE lines; refuses anything else rather than guessing.
static int load_env(const char *root) {
    char path[2048], line[8192];
    if (snprintf(path, sizeof path, "%s/quest-env", root) >= (int)sizeof path) return -1;
    FILE *file = fopen(path, "r");
    if (!file) { fprintf(stderr, "quest-app: missing %s\n", path); return -1; }
    int count = 0;
    while (fgets(line, sizeof line, file)) {
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = 0;
        if (!n) continue;
        char *eq = strchr(line, '=');
        if (!eq || eq == line) { fclose(file); fprintf(stderr, "quest-app: bad quest-env line\n"); return -1; }
        *eq = 0;
        setenv(line, eq + 1, 1);
        printf("quest-app: env %s=%s\n", line, eq + 1);
        count++;
    }
    fclose(file);
    return count;
}

extern void *kl_shim_lookup(const char *name);
extern void qxr_install_libc_extras(void);

// QXR_IMPORT_AUDIT=<file of names>: print every name Klepton's shim tiers
// cannot serve, without running the guest. The file lists a graph's external
// imports (those no guest library defines).
static int audit_imports(const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) return 2;
    char line[512];
    unsigned missing = 0, total = 0;
    while (fgets(line, sizeof line, file)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        total++;
        if (!kl_shim_lookup(line)) { printf("quest-audit: unresolved %s\n", line); missing++; }
    }
    fclose(file);
    printf("quest-audit: %u of %u external imports unresolved\n", missing, total);
    return missing ? 1 : 0;
}

int qxr_native_app(const char *name, const char *root, const char *apk, const char *userdata) {
    if (!name[0] || strchr(name, '/') || root[0] != '/' || apk[0] != '/' || userdata[0] != '/') return 2;
    qxr_install_libc_extras();
    const char *audit = getenv("QXR_IMPORT_AUDIT");
    if (audit && *audit) return audit_imports(audit);
    char profile[128], libdir[2048], assets[2048], crash[2048];
    if (snprintf(profile, sizeof profile, "quest-%s", name) >= (int)sizeof profile ||
        snprintf(libdir, sizeof libdir, "%s/lib/arm64-v8a", root) >= (int)sizeof libdir ||
        snprintf(assets, sizeof assets, "%s/assets", root) >= (int)sizeof assets ||
        snprintf(crash, sizeof crash, "%s/crash.log", userdata) >= (int)sizeof crash) return 2;
    const char *apk_assets = getenv("QXR_APK_ASSETS");
    if (apk_assets && !strcmp(apk_assets, "1")) {
#ifdef QXR_APK_ASSETS_IO
        if (qapk_mount(apk, assets)) { perror("quest: native APK mount"); return 2; }
#else
        fprintf(stderr, "quest: APK-backed content requires an APK_ASSETS=1 host\n");
        return 2;
#endif
    }
    if (load_env(root) < 1) return 2;
    setenv("KL_FILES_DIR", userdata, 1);
    // QXR_LAUNCH_ARGS: SourceVR's developer launch_args.txt, which the guest
    // reads as /sdcard/files/launch_args.txt (Klepton maps /sdcard to userdata).
    const char *launch_args = getenv("QXR_LAUNCH_ARGS");
    if (launch_args && *launch_args) {
        char dir[2048], path[2100];
        snprintf(dir, sizeof dir, "%s/files", userdata);
        mkdir(dir, 0755);
        snprintf(path, sizeof path, "%s/launch_args.txt", dir);
        FILE *file = fopen(path, "w");
        if (file) { fprintf(file, "%s\n", launch_args); fclose(file); printf("quest-app: wrote %s\n", path); }
    }
    setenv("KL_TARGET", name, 1);
    setenv("KL_PERMISSIVE", "0", 1);
    kl_target target = {.name = name, .tree = root, .apk = apk, .assets = assets, .libdir = libdir,
        .entry_lib = "liblauncher", .userdata = profile, .obb = "obb", .kind = KL_GUEST_NATIVE};
    kl_target_apply_host(&target, NULL);
    kl_thread_init();
    kl_fault_set_crash_path(crash);
    kl_fault_install();
    kl_driver_init(&target, libdir, KL_SLINK_SHELL);
    kl_driver_set_phase_hook(phase);
    kl_driver_set_alarm(60);
    if (kl_driver_boot(stdout)) {
        fprintf(stderr, "quest-app: boot failed: %s\n", kl_driver_error());
        kl_driver_report(stdout);
        return 1;
    }
    if (kl_driver_gap_only()) return 0;
    if (kl_driver_lifecycle_begin(stdout)) {
        fprintf(stderr, "quest-app: lifecycle failed: %s\n", kl_driver_error());
        kl_driver_report(stdout);
        return 1;
    }
    const char *seconds_text = getenv("QXR_APP_SECONDS");
    char *end = NULL;
    long seconds = seconds_text ? strtol(seconds_text, &end, 10) : 30;
    // 0 means no limit: run until SIGINT/SIGTERM. Anything unparseable or out of
    // range is refused rather than quietly turned into a short run.
    if (seconds < 0 || seconds > 86400 || (seconds_text && (!*seconds_text || *end))) {
        fprintf(stderr, "quest-app: QXR_APP_SECONDS must be 0 (no limit) or 1-86400, got '%s'\n",
                seconds_text ? seconds_text : "");
        return 2;
    }
    signal(SIGINT, request_quit);
    signal(SIGTERM, request_quit);
    if (seconds) printf("quest-app: pumping looper for up to %lds\n", seconds);
    else printf("quest-app: pumping looper with no time limit (Ctrl-C to stop)\n");
    fflush(stdout);
    double spent = kl_driver_pump(seconds ? (double)seconds : -1.0, &g_quit);
    printf("quest-app: pumped looper for %.1fs\n", spent);
    phase("bounded native startup probe finished; XR pixels unverified");
    kl_driver_report(stdout);
    extern void qxr_gl_upload_report(void);
    qxr_gl_upload_report();
    extern void qxr_gl_split_report(void);
    qxr_gl_split_report();
    fflush(stdout);
    // The guest's own threads are still running; leave without unwinding them.
    _Exit(0);
}
