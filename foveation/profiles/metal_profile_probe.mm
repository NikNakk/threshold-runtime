// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Actual Metal descriptors and decoded coordinates; no rendering or GPU
// timings.
#include "foveation/u_foveation.h"
#include "foveation/u_foveation_angular.h"
#include "metal/m_metal_foveation.h"
#include "psvr2_geometry.h"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static float active_core = 20, active_edge = 35;
struct Map {
  id<MTLRasterizationRateMap> object = nil;
  std::vector<float> horizontal, vertical;
  float sigma = 0, blend = 1;
  Map() = default;
  Map(const Map &) = delete;
  Map &operator=(const Map &) = delete;
  Map(Map &&b)
      : object(b.object), horizontal(std::move(b.horizontal)),
        vertical(std::move(b.vertical)), sigma(b.sigma), blend(b.blend) {
    b.object = nil;
  }
  ~Map() { [object release]; }
};
static Map from_rates(id<MTLDevice> device, unsigned w, unsigned h,
                      const std::vector<float> &x,
                      const std::vector<float> &y) {
  Map m;
  m.horizontal = x;
  m.vertical = y;
  auto *layer = [[MTLRasterizationRateLayerDescriptor alloc]
      initWithSampleCount:MTLSizeMake(x.size(), y.size(), 1)
               horizontal:x.data()
                 vertical:y.data()];
  auto *desc = [MTLRasterizationRateMapDescriptor
      rasterizationRateMapDescriptorWithScreenSize:MTLSizeMake(w, h, 1)
                                             layer:layer];
  m.object = [device newRasterizationRateMapWithDescriptor:desc];
  [layer release];
  if (!m.object) {
    fprintf(stderr, "Metal rejected rate map\n");
    exit(2);
  }
  return m;
}
static Map angular(id<MTLDevice> device, const u_foveation_angular_target &t,
                   int shape, float sigma, float yaw, float pitch) {
  u_foveation_angular_config c = {
      .3f, 12, 27, 2, false, (u_foveation_angular_shape)shape, sigma};
  u_foveation_angular_history history = {yaw, pitch, 0, true};
  // This study compares the fixed 20/35 shape even when moving its centre.
  c.core = active_core;
  c.edge = active_edge;
  u_foveation_angular_recipe recipe = {};
  u_foveation_angular_build_recipe(&c, &t, &history, &recipe);
  Map m = from_rates(device, t.width, t.height,
                     {recipe.horizontal, recipe.horizontal + 64},
                     {recipe.vertical, recipe.vertical + 32});
  m.sigma = sigma;
  return m;
}
static Map fb(id<MTLDevice> device, const u_foveation_angular_target &t,
              int profile, bool tracked, float yaw, float pitch,
              float blend = 1) {
  uint32_t zx[2] = {}, zy[2] = {};
  float sx[2] = {}, sy[2] = {};
  for (unsigned i = 0; i < 2; ++i) {
    auto v = t.views[i];
    float u = tracked ? (tanf(yaw * M_PI / 180) - tanf(v.left)) /
                            (tanf(v.right) - tanf(v.left))
                      : .5f;
    float vv = tracked ? (tanf(v.up) - tanf(pitch * M_PI / 180)) /
                             (tanf(v.up) - tanf(v.down))
                       : .5f;
    zx[i] = (uint32_t)std::clamp(floorf((v.x + u * v.width) / t.width * 16),
                                 0.f, 15.f);
    zy[i] = (uint32_t)std::clamp(floorf((v.y + vv * v.height) / t.height * 16),
                                 0.f, 15.f);
    sx[i] = float(v.width) / t.width;
    sy[i] = float(v.height) / t.height;
  }
  m_metal_foveation_map result = {};
  if (!m_metal_foveation_map_build_for_zones(
          (void *)device, t.width, t.height, zx, zy, sx, sy, 2,
          u_foveation_profile_get(profile), &result))
    exit(3);
  std::vector<float> x(result.horizontal_rates, result.horizontal_rates + 16),
      y(result.vertical_rates, result.vertical_rates + 16);
  m_metal_foveation_map_release(&result);
  for (auto &r : x)
    r = 1.f - blend * (1.f - r);
  for (auto &r : y)
    r = 1.f - blend * (1.f - r);
  Map m = from_rates(device, t.width, t.height, x, y);
  m.blend = blend;
  return m;
}
static double budget(const Map &m, unsigned w, unsigned h) {
  auto s = [m.object physicalSizeForLayer:0];
  return double(s.width) * s.height / w / h;
}
static NSArray *floats(const std::vector<float> &v) {
  NSMutableArray *a = [NSMutableArray arrayWithCapacity:v.size()];
  for (float x : v)
    [a addObject:@(x)];
  return a;
}
static NSDictionary *record(const Map &m, const char *name, const char *layout,
                            const u_foveation_angular_target &t, float yaw,
                            float pitch, double target) {
  auto size = [m.object physicalSizeForLayer:0];
  std::vector<float> x, y;
  for (unsigned i = 0; i <= 2048; ++i) {
    float f = float(i) / 2048;
    x.push_back([m.object mapScreenToPhysicalCoordinates:MTLCoordinate2DMake(
                                                             f * t.width, 0)
                                                forLayer:0]
                    .x);
    y.push_back([m.object mapScreenToPhysicalCoordinates:MTLCoordinate2DMake(
                                                             0, f * t.height)
                                                forLayer:0]
                    .y);
  }
  double sx = 0, sy = 0;
  for (float v : m.horizontal)
    sx += v;
  for (float v : m.vertical)
    sy += v;
  double mean_budget = (sx / m.horizontal.size()) * (sy / m.vertical.size());
  // Metal's first/last samples are endpoints of an equidistant PLF.
  double ax = (sx - .5 * (m.horizontal.front() + m.horizontal.back())) /
              (m.horizontal.size() - 1);
  double ay = (sy - .5 * (m.vertical.front() + m.vertical.back())) /
              (m.vertical.size() - 1);
  NSMutableArray *views = [NSMutableArray array];
  for (auto v : t.views)
    [views addObject:@{
      @"rect" : @[ @(v.x), @(v.y), @(v.width), @(v.height) ],
      @"fov_radians" : @[ @(v.left), @(v.right), @(v.up), @(v.down) ]
    }];
  return @{
    @"profile" : @(name),
    @"layout" : @(layout),
    @"width" : @(t.width),
    @"height" : @(t.height),
    @"views" : views,
    @"gaze_degrees" : @[ @(yaw), @(pitch) ],
    @"sigma_degrees" : @(m.sigma),
    @"fb_blend" : @(m.blend),
    @"physical_width" : @(size.width),
    @"physical_height" : @(size.height),
    @"physical_budget" : @(budget(m, t.width, t.height)),
    @"covered_budget" : @(double(x.back()) * y.back() / t.width / t.height),
    @"sample_mean_budget" : @(mean_budget),
    @"descriptor_budget" : @(ax * ay),
    @"match_target" : @(target),
    @"horizontal_rates" : floats(m.horizontal),
    @"vertical_rates" : floats(m.vertical),
    @"decoded_x" : floats(x),
    @"decoded_y" : floats(y)
  };
}
int main(int argc, char **argv) {
  @autoreleasepool {
    if (argc != 4 && argc != 6) {
      fprintf(stderr, "usage: probe eye_width height output.json [active_core "
                      "active_edge]\n");
      return 1;
    }
    if (argc == 6) {
      active_core = atof(argv[4]);
      active_edge = atof(argv[5]);
      if (!std::isfinite(active_core) || !std::isfinite(active_edge) ||
          active_core < 1 || active_edge < active_core + 1)
        return 1;
    }
    unsigned w = atoi(argv[1]), h = atoi(argv[2]);
    if (!w || !h || w > 8192 || h > 16384)
      return 1;
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device || ![device supportsRasterizationRateMapWithLayerCount:1])
      return 77;
    NSMutableArray *rows = [NSMutableArray array];
    for (unsigned layout = 0; layout < 3; ++layout) {
      const char *name = layout == 0   ? "separate-eye"
                         : layout == 1 ? "packed-stereo"
                                       : "overlapping-eye-union";
      u_foveation_angular_target t = {layout == 1 ? 2 * w : w, h, {}};
      for (unsigned i = 0; i < 2; ++i) {
        unsigned eye = layout == 0 ? 0 : i;
        t.views[i] = {int32_t(layout == 1 ? i * w : 0),
                      0,
                      int32_t(w),
                      int32_t(h),
                      kFovs[eye][0],
                      kFovs[eye][1],
                      kFovs[eye][2],
                      kFovs[eye][3]};
      }
      double target = budget(angular(device, t, 0, 0, 0, 0), t.width, t.height);
      // Tune at centred gaze once; shifted-gaze comparisons reuse these
      // parameters.
      float sigmas[4] = {};
      for (int shape = 1; shape <= 3; ++shape) {
        float lo = .25f, hi = 180, best = lo;
        double error = 1e9;
        for (unsigned iteration = 0; iteration < 48; ++iteration) {
          float mid = (lo + hi) * .5f;
          Map m = angular(device, t, shape, mid, 0, 0);
          double b = budget(m, t.width, t.height);
          if (fabs(b - target) < error) {
            error = fabs(b - target);
            best = mid;
          }
          if (b < target)
            lo = mid;
          else
            hi = mid;
        }
        sigmas[shape] = best;
      }
      float flo = 0, fhi = 1, fbest = 0;
      double ferr = 1e9;
      for (unsigned i = 0; i < 40; ++i) {
        float mid = (flo + fhi) * .5f;
        double b = budget(fb(device, t, 2, true, 0, 0, mid), t.width, t.height);
        if (fabs(b - target) < ferr) {
          ferr = fabs(b - target);
          fbest = mid;
        }
        if (b > target)
          flo = mid;
        else
          fhi = mid;
      }
      for (unsigned shift = 0; shift < 3; ++shift) {
        float yaw = shift == 1 ? 20 : 0, pitch = shift == 2 ? 16 : 0;
        [rows addObject:record(angular(device, t, 0, 0, yaw, pitch),
                               "smoothstep", name, t, yaw, pitch, target)];
        const char *names[] = {"", "gaussian-clamped", "gaussian-floor",
                               "gaussian-core"};
        for (int shape = 1; shape <= 3; ++shape)
          [rows addObject:record(angular(device, t, shape, sigmas[shape], yaw,
                                         pitch),
                                 names[shape], name, t, yaw, pitch, target)];
        for (int level = 0; level < 3; ++level) {
          const char *names[] = {"fb-low", "fb-medium", "fb-high"};
          [rows addObject:record(fb(device, t, level, true, yaw, pitch),
                                 names[level], name, t, yaw, pitch, target)];
        }
        [rows addObject:record(fb(device, t, 2, true, yaw, pitch, fbest),
                               "fb-high-budget-blend", name, t, yaw, pitch,
                               target)];
        if (!shift)
          [rows addObject:record(fb(device, t, 2, false, 0, 0),
                                 "fb-high-fixed-image-centre", name, t, 0, 0,
                                 target)];
      }
    }
    NSDictionary *root = @{
      @"active_core_degrees" : @(active_core),
      @"active_edge_degrees" : @(active_edge),
      @"device" : device.name,
      @"registry_id" : @(device.registryID),
      @"method" : @"Native Metal physical dimensions and decoded coordinates, "
                  @"no GPU timing",
      @"rows" : rows
    };
    NSData *data =
        [NSJSONSerialization dataWithJSONObject:root
                                        options:NSJSONWritingPrettyPrinted
                                          error:NULL];
    if (![data writeToFile:@(argv[3]) atomically:YES])
      return 1;
    [device release];
    return 0;
  }
}
