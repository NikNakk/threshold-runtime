// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Steam for Android games bought on Steam: the Mac's own Steam client, no emulation.
//
// Valve's Android libsteam_api.so dlopens libsteamclient.so, which Lepton provides on a Steam
// Frame. The macOS client ships the same C++ interfaces (Itanium ABI on both sides) in an arm64
// steamclient.dylib, so that dlopen is answered with it and the game talks to the running Steam
// app. Steam decides whether the account owns the game; nothing here bypasses or imitates that,
// and without Steam running and signed in the game's own check fails as it should.
// linux/host/kl_steambridge.c does the same for the Linux build of Half-Life: Alyx.
//
// Off unless the profile sets QXR_STEAM_APP_ID.
#include "klepton.h"
#include <ctype.h>
#include <dlfcn.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *client;

// Steam's crash handler would take the task's Mach exception port, and with it every fault the
// host repairs or reports.
static long no_breakpad(void) { return 0; }

static void *client_symbol(const char *name) {
    if (!strncmp(name, "Breakpad_", 9)) return (void *)no_breakpad;
    return dlsym(client, name);
}

int qxr_steam_client_install(void) {
    const char *app = getenv("QXR_STEAM_APP_ID");
    if (!app || !*app) return 0;
    for (const char *c = app; *c; c++)
        if (!isdigit((unsigned char)*c)) { fprintf(stderr, "quest-steam: QXR_STEAM_APP_ID must be a number\n"); return -1; }
    // Before the library loads: it reads these as it starts.
    setenv("SteamAppId", app, 1);
    setenv("SteamGameId", app, 1);
    const char *home = getenv("HOME");
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steamclient.dylib", home ? home : "");
    client = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!client) { fprintf(stderr, "quest-steam: Steam's client library could not be loaded: %s\n", dlerror()); return -1; }
    kl_dl_add_host_module("libsteamclient.so", client_symbol);
    printf("quest-steam: using the Mac's Steam client for app %s\n", app);
    return 0;
}
