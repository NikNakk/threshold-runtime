// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Wrap the existing full-rate Vulkan FDM pixel probe without copying it here.
// Deliberately attach an external map to its first colour target. The explicit
// FDM declaration must win, even with fdm_rate disabled and a full-rate result.
#define VK_USE_PLATFORM_METAL_EXT
#include <vulkan/vulkan.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "threshold_foveation.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>

static VkDevice test_device;
static VkImage test_target;
static VkImageCreateInfo test_info;
static unsigned bound_maps;
static VkResult test_create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
                                  const VkAllocationCallbacks *allocator, VkDevice *device) {
    const char **names = calloc(info->enabledExtensionCount + 1, sizeof(*names)); assert(names);
    for (unsigned i = 0; i < info->enabledExtensionCount; i++) names[i] = info->ppEnabledExtensionNames[i];
    names[info->enabledExtensionCount] = VK_EXT_METAL_OBJECTS_EXTENSION_NAME;
    VkDeviceCreateInfo copy = *info;
    copy.enabledExtensionCount++; copy.ppEnabledExtensionNames = names;
    VkResult result = vkCreateDevice(physical, &copy, allocator, device);
    if (result == VK_SUCCESS) test_device = *device;
    free(names); return result;
}
static VkResult test_create_image(VkDevice device, const VkImageCreateInfo *info,
                                 const VkAllocationCallbacks *allocator, VkImage *image) {
    VkImageCreateInfo copy = *info;
    int target = !test_target && (info->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VkExportMetalObjectCreateInfoEXT export_info = {.sType = VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECT_CREATE_INFO_EXT,
        .pNext = info->pNext, .exportObjectType = VK_EXPORT_METAL_OBJECT_TYPE_METAL_TEXTURE_BIT_EXT};
    if (target) copy.pNext = &export_info;
    VkResult result = vkCreateImage(device, &copy, allocator, image);
    if (result == VK_SUCCESS && target) { test_target = *image; test_info = *info; }
    return result;
}
static VkResult test_bind_image(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    VkResult result = vkBindImageMemory(device, image, memory, offset);
    if (result != VK_SUCCESS || image != test_target) return result;
    PFN_vkExportMetalObjectsEXT export_objects = (void *)vkGetDeviceProcAddr(test_device, "vkExportMetalObjectsEXT");
    assert(export_objects);
    VkExportMetalTextureInfoEXT texture = {.sType = VK_STRUCTURE_TYPE_EXPORT_METAL_TEXTURE_INFO_EXT,
        .image = image, .plane = VK_IMAGE_ASPECT_COLOR_BIT};
    VkExportMetalObjectsInfoEXT exports = {.sType = VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECTS_INFO_EXT, .pNext = &texture};
    export_objects(device, &exports); assert(texture.mtlTexture);
    id<MTLDevice> metal = ((id<MTLTexture>)texture.mtlTexture).device;
    MTLRasterizationRateMapDescriptor *desc = [MTLRasterizationRateMapDescriptor
        rasterizationRateMapDescriptorWithScreenSize:MTLSizeMake(test_info.extent.width, test_info.extent.height, 1)];
    for (unsigned l = 0; l < test_info.arrayLayers; l++) {
        MTLRasterizationRateLayerDescriptor *layer = [[MTLRasterizationRateLayerDescriptor alloc]
            initWithSampleCount:MTLSizeMake(2, 2, 1)];
        layer.horizontal[0] = @.25f; layer.horizontal[1] = @1.f;
        layer.vertical[0] = @1.f; layer.vertical[1] = @.25f;
        [desc setLayer:layer atIndex:l]; [layer release];
    }
    id<MTLRasterizationRateMap> map = [metal newRasterizationRateMapWithDescriptor:desc]; assert(map);
    assert(!tf_metal_set_texture_map(texture.mtlTexture, map)); [map release]; bound_maps++;
    puts("Attached a conflicting external map to the explicit-FDM colour image");
    return result;
}
#define vkCreateDevice test_create_device
#define vkCreateImage test_create_image
#define vkBindImageMemory test_bind_image
#define main existing_fdm_probe_main
#include TF_FDM_PROBE_SOURCE
#undef main
#undef vkCreateDevice
#undef vkCreateImage
#undef vkBindImageMemory
int main(int argc, char **argv) { @autoreleasepool {
    int result = existing_fdm_probe_main(argc, argv);
    assert(bound_maps == 1);
    return result;
} }
