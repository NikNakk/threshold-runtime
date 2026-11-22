// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// CPU wall time for policy preparation/cache operations; encodes no GPU work.
#include "metal/m_metal_foveation_angular.h"
#include "psvr2_geometry.h"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <chrono>
#include <vector>
static uint64_t now() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
int main(int argc, char **argv) {
  @autoreleasepool {
    if (argc != 3)
      return 1;
    NSData *input = [NSData dataWithContentsOfFile:@(argv[1])];
    NSDictionary *model = [NSJSONSerialization JSONObjectWithData:input
                                                          options:0
                                                            error:NULL];
    if (!model)
      return 1;
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device || ![device supportsRasterizationRateMapWithLayerCount:1])
      return 77;
    NSMutableArray *rows = [NSMutableArray array];
    const char *names[] = {"smoothstep", "gaussian-clamped", "gaussian-floor",
                           "gaussian-core"};
    volatile float sink = 0;
    for (int shape = 0; shape < 4; ++shape) {
      float sigma = 0;
      for (NSDictionary *r in model[@"rows"])
        if ([r[@"layout"] isEqual:@"separate-eye"] &&
            [r[@"profile"] isEqual:@(names[shape])] &&
            [r[@"gaze_degrees"] isEqual:@[ @0, @0 ]])
          sigma = [r[@"sigma_degrees"] floatValue];
      u_foveation_angular_config c = {
          .3f, 20, 35, 2, true, (u_foveation_angular_shape)shape, sigma};
      u_foveation_angular_target t = {2800, 2856, {}};
      for (auto &v : t.views)
        v = {0,           0,           2800,        2856,
             kFovs[0][0], kFovs[0][1], kFovs[0][2], kFovs[0][3]};
      u_foveation_angular_history h = {0, 0, 0, true};
      u_foveation_angular_recipe recipe = {};
      const unsigned count = 20000;
      uint64_t start = now();
      for (unsigned i = 0; i < count; ++i) {
        h.yaw = float(i % 31) - 15;
        u_foveation_angular_build_recipe(&c, &t, &h, &recipe);
        sink = sink + recipe.horizontal[i % 64];
      }
      double recipe_us = (now() - start) * .001 / count;
      auto *cache = m_metal_foveation_angular_create((void *)device, &c);
      if (!cache)
        return 2;
      m_metal_foveation_angular_result out = {};
      std::vector<double> misses;
      for (unsigned i = 0; i < 64; ++i) {
        t.width = 2800 + i;
        for (auto &v : t.views)
          v.width = t.width;
        start = now();
        if (!m_metal_foveation_angular_lookup(cache, &t, true, 0, 0, false,
                                              &out))
          return 2;
        misses.push_back((now() - start) * .001);
      }
      t.width = 2800;
      for (auto &v : t.views)
        v.width = 2800;
      if (!m_metal_foveation_angular_lookup(cache, &t, true, 0, 0, false, &out))
        return 2;
      start = now();
      for (unsigned i = 0; i < 100000; ++i)
        if (!m_metal_foveation_angular_lookup(cache, &t, true, 0, 0, false,
                                              &out))
          return 2;
      double hit_ns = double(now() - start) / 100000;
      std::sort(misses.begin(), misses.end());
      [rows addObject:@{
        @"profile" : @(names[shape]),
        @"sigma_degrees" : @(sigma),
        @"recipe_us" : @(recipe_us),
        @"cold_lookup_median_us" : @(misses[32]),
        @"cached_lookup_ns" : @(hit_ns)
      }];
      m_metal_foveation_angular_destroy(cache);
    }
    NSDictionary *result = @{
      @"device" : device.name,
      @"rows" : rows,
      @"sink" : @(sink),
      @"note" :
          @"Single-process CPU wall timing. No IPC or GPU commands. Recipe "
          @"only on cache miss; hits do not evaluate Gaussian/trig functions."
    };
    NSData *data =
        [NSJSONSerialization dataWithJSONObject:result
                                        options:NSJSONWritingPrettyPrinted
                                          error:NULL];
    [device release];
    return [data writeToFile:@(argv[2]) atomically:YES] ? 0 : 1;
  }
}
