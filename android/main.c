// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
#include "bridge.h"
#include "klepton.h"
#include <stdio.h>
#include <string.h>
extern int qxr_unity_app(const char *, const char *, const char *, const char *);
extern int qxr_native_app(const char *, const char *, const char *, const char *);
extern void qxr_install_libc_extras(void);

int main(int argc, char **argv) {
    if (argc != 3 && argc != 5 && argc != 9 && argc != 10) {
        fprintf(stderr, "usage: quest_host --loader /absolute/loader.dylib [--fixture /path/guest.so | --openbrush /app/root --apk /app.apk --userdata /scratch/profile\n"
                        "       | --unity-app NAME /app/root --apk /app.apk --userdata /scratch/profile\n"
                        "       | --native-app NAME /app/root --apk /app.apk --userdata /scratch/profile]\n");
        return 2;
    }
    if (strcmp(argv[1], "--loader") || (argc == 5 && strcmp(argv[3], "--fixture"))) return 2;
    if (argc == 9 && (strcmp(argv[3], "--openbrush") || strcmp(argv[5], "--apk") || strcmp(argv[7], "--userdata"))) return 2;
    if (argc == 10 && ((strcmp(argv[3], "--unity-app") && strcmp(argv[3], "--native-app")) ||
                       strcmp(argv[6], "--apk") || strcmp(argv[8], "--userdata"))) return 2;
    if (qxr_open_loader(argv[2])) return 1;
    if (argc == 9) return qxr_unity_app("openbrush", argv[4], argv[6], argv[8]);
    if (argc == 10 && !strcmp(argv[3], "--native-app")) return qxr_native_app(argv[4], argv[5], argv[7], argv[9]);
    if (argc == 10) return qxr_unity_app(argv[4], argv[5], argv[7], argv[9]);
    if (argc == 3) {
        PFN_xrEnumerateInstanceExtensionProperties enumerate = qxr_lookup("xrEnumerateInstanceExtensionProperties");
        uint32_t count = 0;
        if (XR_FAILED(enumerate(NULL, 0, &count, NULL))) return 1;
        printf("quest: native loader ready; %u guest extensions; no instance/session created\n", count);
        return 0;
    }
    kl_thread_init();
    qxr_install_libc_extras();
    kl_image *image = kl_load_auto(argv[4]);
    if (!image) { fprintf(stderr, "quest: %s\n", kl_error()); return 1; }
    const kl_stats *stats = kl_get_stats(image);
    if (stats->imports_missing || stats->tls_refused || stats->x18_refused) {
        fprintf(stderr, "quest: unresolved imports or refused instruction repairs\n");
        return 1;
    }
    kl_run_init(image);
    int (*entry)(void) = kl_sym(image, "quest_fixture");
    if (!entry) return 1;
    int result = entry();
    printf("quest: Android ARM64 fixture %s (%d); %u bound imports\n",
           result ? "FAIL" : "PASS", result, stats->imports_bound);
    return result ? 1 : 0;
}
