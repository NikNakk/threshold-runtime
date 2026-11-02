// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Guest XR_KHR_opengl_es_enable served through the host's XR_KHR_metal_enable.
// The guest's GLES runs on Klepton's ANGLE (Metal); runtime-owned Metal images
// are wrapped as ANGLE GL textures, and release is GPU-ordered with a Metal
// shared event instead of glFinish.
#ifndef QUEST_GLES_METAL_H
#define QUEST_GLES_METAL_H
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>

// Configure once with the host loader's entry point.
void qgm_init(PFN_xrGetInstanceProcAddr host);
// The adapter's replacement for a function on a GLES-enabled instance, or NULL
// when the host function should be used unchanged.
PFN_xrVoidFunction qgm_proc(const char *name);
#endif
