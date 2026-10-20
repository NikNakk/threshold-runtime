// Copyright 2026, Nick Kennedy
// SPDX-License-Identifier: BSL-1.0
// Exact fifth user run request, decoded from observational logs against vk.xml.
// No game bytes or disassembly; portability and optional profile additions are not in this capture.
#include <vulkan/vulkan.h>
#include <string.h>
struct alyx_captured_device { VkDeviceCreateInfo ci; VkDeviceQueueCreateInfo queue;
float priority; VkPhysicalDeviceFeatures core;
VkPhysicalDeviceMultiviewFeatures feature0;
VkPhysicalDeviceDynamicRenderingFeatures feature1;
VkPhysicalDeviceDynamicRenderingLocalReadFeatures feature2;
VkPhysicalDeviceHostImageCopyFeatures feature3;
};
static void alyx_captured_device_init(struct alyx_captured_device *r) {
memset(r,0,sizeof *r);
static const VkBool32 words[]={0,1,1,1,0,1,1,1,0,1,1,1,1,1,1,0,1,1,1,1,1,1,1,1,0,1,1,1,1,1,0,1,1,1,1,1,1,1,0,0,1,1,0,1,0,0,0,0,0,0,0,0,0,0,1};
_Static_assert(sizeof words==sizeof r->core,"feature ABI");
memcpy(&r->core,words,sizeof words);
static const char *extensions[]={"VK_KHR_swapchain","VK_KHR_dedicated_allocation","VK_KHR_external_fence","VK_KHR_external_memory","VK_KHR_external_semaphore","VK_KHR_get_memory_requirements2","VK_KHR_image_format_list","VK_EXT_metal_objects","VK_KHR_descriptor_update_template","VK_KHR_image_format_list","VK_KHR_maintenance1","VK_KHR_maintenance2","VK_EXT_separate_stencil_usage","VK_KHR_swapchain_mutable_format","VK_KHR_dynamic_rendering","VK_KHR_dynamic_rendering_local_read","VK_KHR_depth_stencil_resolve","VK_KHR_create_renderpass2","VK_EXT_host_image_copy","VK_KHR_multiview"};
r->priority=1; r->queue=(VkDeviceQueueCreateInfo){.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueCount=1,.pQueuePriorities=&r->priority};
r->feature0.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES;
r->feature0.multiview=1;
r->feature1.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
r->feature1.dynamicRendering=1;
r->feature0.pNext=&r->feature1;
r->feature2.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES;
r->feature2.dynamicRenderingLocalRead=1;
r->feature1.pNext=&r->feature2;
r->feature3.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES;
r->feature3.hostImageCopy=1;
r->feature2.pNext=&r->feature3;
r->ci=(VkDeviceCreateInfo){.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&r->feature0,.pEnabledFeatures=&r->core,.queueCreateInfoCount=1,.pQueueCreateInfos=&r->queue,.enabledExtensionCount=sizeof extensions/sizeof extensions[0],.ppEnabledExtensionNames=extensions};
}
