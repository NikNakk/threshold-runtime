// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
#ifndef QUEST_FRAME_CONTROLLER_H
#define QUEST_FRAME_CONTROLLER_H
#include "bridge.h"
#include <stddef.h>

// Writes the Touch path for a Steam Frame controller path; NULL if Touch has no such input.
const char *qxr_frame_to_touch(const char *path, char *out, size_t size);
// Called with the host's function; returns a wrapper for the two that name controller profiles.
PFN_xrVoidFunction qxr_frame_controller_proc(PFN_xrGetInstanceProcAddr host, XrInstance instance,
                                             const char *name, PFN_xrVoidFunction function);
// Forget a destroyed instance; its handle may be used again for a new one.
void qxr_frame_controller_forget(XrInstance instance);
#endif
