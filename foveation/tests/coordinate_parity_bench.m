// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: LGPL-2.1-or-later
// Compare the actual legacy DXMT helper and shared helper on identical maps.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <threshold_foveation.h>
#include <mach/mach_time.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
typedef int NTSTATUS;
typedef uint64_t obj_handle_t;
#define STATUS_SUCCESS 0
struct WMTSize { uint64_t width, height, depth; };
struct unixcall_rate_map_inverse_positions { uint64_t device, map; struct WMTSize logical_size; obj_handle_t ret; };
#ifndef TF_LEGACY_HELPER_SOURCE
#error TF_LEGACY_HELPER_SOURCE must name the extracted legacy DXMT helper
#endif
#include TF_LEGACY_HELPER_SOURCE
static double ns_per_tick;
static double elapsed(uint64_t start) { return (mach_absolute_time() - start) * ns_per_tick; }
static id<MTLBuffer> old(id<MTLDevice> device, id<MTLRasterizationRateMap> map) {
    struct unixcall_rate_map_inverse_positions p = {.device=(uint64_t)device, .map=(uint64_t)map};
    legacy_positions(&p); return (id<MTLBuffer>)p.ret;
}
static id<MTLRasterizationRateMap> make_map(id<MTLDevice> device, unsigned phase) {
    MTLRasterizationRateLayerDescriptor *layer = [[MTLRasterizationRateLayerDescriptor alloc] initWithSampleCount:MTLSizeMake(16,16,1)];
    for (unsigned i=0;i<16;++i) {
        layer.horizontal[i] = @((i>=5+phase && i<=8+phase)?1.f:.5f);
        layer.vertical[i] = @((i>=6 && i<=9)?1.f:.5f);
    }
    MTLRasterizationRateMapDescriptor *desc = [MTLRasterizationRateMapDescriptor rasterizationRateMapDescriptorWithScreenSize:MTLSizeMake(2048,1024,1) layer:layer];
    id<MTLRasterizationRateMap> map = [device newRasterizationRateMapWithDescriptor:desc];
    [layer release]; return map;
}
int main(void) { @autoreleasepool {
    mach_timebase_info_data_t timebase; mach_timebase_info(&timebase); ns_per_tick=(double)timebase.numer/timebase.denom;
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    if (!device || ![device supportsRasterizationRateMapWithLayerCount:1]) return 77;
    const unsigned cold=128, warm=200000;
    double cold_old=0,cold_shared=0,warm_old=0,warm_shared=0;
    for (unsigned i=0;i<cold;++i) { @autoreleasepool {
        id<MTLRasterizationRateMap> map=make_map(device,i%3);
        if (!map) return 1;
        uint64_t t=mach_absolute_time();
        id<MTLBuffer> a = i%2 ? tf_metal_copy_coordinate_buffer(map,0) : old(device,map);
        double first=elapsed(t); t=mach_absolute_time();
        id<MTLBuffer> b = i%2 ? old(device,map) : tf_metal_copy_coordinate_buffer(map,0);
        double second=elapsed(t);
        if (!a || !b || a.length != b.length || memcmp(a.contents,b.contents,a.length)) {
            puts("FAIL coordinate tables differ"); return 1;
        }
        cold_old += i%2 ? second : first; cold_shared += i%2 ? first : second;
        [a release]; [b release]; [map release];
    } }
    id<MTLRasterizationRateMap> map=make_map(device,0);
    [old(device,map) release]; tf_metal_release(tf_metal_copy_coordinate_buffer(map,0));
    // Alternate blocks to reduce ordering/drift bias. Include retain/release in both paths.
    for (unsigned block=0;block<20;++block) {
        uint64_t t=mach_absolute_time();
        for(unsigned i=0;i<warm/20;++i) {
            id<MTLBuffer> b=block%2 ? tf_metal_copy_coordinate_buffer(map,0) : old(device,map); [b release];
        }
        double first=elapsed(t); t=mach_absolute_time();
        for(unsigned i=0;i<warm/20;++i) {
            id<MTLBuffer> b=block%2 ? old(device,map) : tf_metal_copy_coordinate_buffer(map,0); [b release];
        }
        double second=elapsed(t); warm_old += block%2 ? second : first; warm_shared += block%2 ? first : second;
    }
    printf("PASS byte-identical tables maps=%u cold_legacy_us=%.3f cold_shared_us=%.3f warm_legacy_ns=%.3f warm_shared_ns=%.3f iterations=%u\n",
           cold,cold_old/cold/1000,cold_shared/cold/1000,warm_old/warm,warm_shared/warm,warm);
    [map release]; [device release]; return 0;
} }
