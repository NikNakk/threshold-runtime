// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// ABI subset of Monado's experimental XR_MNDX_foveation_metal, version 3.
#ifndef QXR_MONADO_FOVEATION_H
#define QXR_MONADO_FOVEATION_H
#include <openxr/openxr.h>
#define QXR_TYPE_FOVEATION_METAL_STATE ((XrStructureType)0x7fff5057)
#define QXR_TYPE_FOVEATION_METAL_PACKED_STATE ((XrStructureType)0x7fff5058)
#define QXR_TYPE_FOVEATION_METAL_IMAGE_LAYOUT ((XrStructureType)0x7fff5059)
struct qxr_foveation_metal_state {
    XrStructureType type;
    void *next;
    XrBool32 enabled;
    void *map;
    uint32_t physical_width, physical_height, revision;
};
struct qxr_foveation_metal_view { uint32_t view_index; XrRect2Di rect; };
struct qxr_foveation_metal_packed_state {
    XrStructureType type;
    void *next;
    uint32_t view_count;
    const struct qxr_foveation_metal_view *views;
    uint32_t horizontal_count, vertical_count;
    float horizontal[16], vertical[16];
    uint32_t boundary_count;
    float x[129], y[129];
};
struct qxr_foveation_metal_layout { XrStructureType type; const void *next; XrBool32 vertical_flip; };
#define QXR_TYPE_FOVEATION_ANGULAR_PROFILE ((XrStructureType)0x7fff505a)
#define QXR_TYPE_FOVEATION_ANGULAR_SHAPE ((XrStructureType)0x7fff505d)
struct qxr_foveation_angular_shape {
    XrStructureType type;
    const void *next;
    int32_t shape;
    float sigma;
};
struct qxr_foveation_angular_profile {
    XrStructureType type;
    const void *next;
    float outer, core, edge, step;
    XrBool32 tracked;
};
typedef XrResult (XRAPI_PTR *qxr_get_foveation_metal_fn)(XrSwapchain, uint32_t, uint32_t,
                                                       struct qxr_foveation_metal_state *);
#endif
