// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
#ifndef QUEST_XR_BRIDGE_H
#define QUEST_XR_BRIDGE_H
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>

// Configure once, before any guest threads. The host loader stays resident.
int qxr_open_loader(const char *absolute_path);
int qxr_init(PFN_xrGetInstanceProcAddr host);
void *qxr_lookup(const char *name);
XrResult XRAPI_CALL qxr_get_proc(XrInstance instance, const char *name,
                                PFN_xrVoidFunction *function);
#endif
