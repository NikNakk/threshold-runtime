// Copyright 2026, Nick Kennedy
// SPDX-License-Identifier: BSL-1.0
// Host-owned reproduction of the 20 October Alyx vkCreateDevice request.
// No guest modules, Steam, Monado, headset, game code or binary patching.
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,
                          .apiVersion=argc>1 ? VK_API_VERSION_1_2 : VK_API_VERSION_1_3};
    const char *ie="VK_KHR_portability_enumeration";
    VkInstanceCreateInfo ic={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo=&app,.flags=VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
        .enabledExtensionCount=1,.ppEnabledExtensionNames=&ie};
    VkInstance instance;
    VkResult r=vkCreateInstance(&ic,0,&instance);printf("instance=%d api=%u\n",r,app.apiVersion);
    if(r)return 1;
    uint32_t n=1;VkPhysicalDevice pd;
    r=vkEnumeratePhysicalDevices(instance,&n,&pd);assert(r==VK_SUCCESS && n);
    VkPhysicalDeviceProperties props;vkGetPhysicalDeviceProperties(pd,&props);
    printf("device=%s driverVersion=%u\n",props.deviceName,props.driverVersion);
    const VkBool32 core_words[]={0,1,1,1,0,1,1,1,0,1,1,1,1,1,1,0,1,1,1,1,1,1,1,1,0,1,1,1,1,1,0,1,1,1,1,1,1,1,0,0,1,1,0,1,0,0,0,0,0,0,0,0,0,0,1};
    VkPhysicalDeviceFeatures core;
    _Static_assert(sizeof core==sizeof core_words,"core feature ABI");
    memcpy(&core,core_words,sizeof core);
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT state3={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT,
        .extendedDynamicState3SampleLocationsEnable=1,.extendedDynamicState3ColorWriteMask=1};
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT state={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT,
        .pNext=&state3,.extendedDynamicState=1};
    VkPhysicalDeviceHostImageCopyFeatures copy={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES,.pNext=&state,.hostImageCopy=1};
    VkPhysicalDeviceDynamicRenderingLocalReadFeatures local={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES,
        .pNext=&copy,.dynamicRenderingLocalRead=1};
    VkPhysicalDeviceDynamicRenderingFeatures dynamic={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
        .pNext=&local,.dynamicRendering=1};
    VkPhysicalDeviceMultiviewFeatures multiview={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES,.pNext=&dynamic,.multiview=1};
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT supported={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 query={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&supported};
    vkGetPhysicalDeviceFeatures2(pd,&query);
    printf("sampleLocationsEnable=%u colorWriteMask=%u\n",supported.extendedDynamicState3SampleLocationsEnable,
           supported.extendedDynamicState3ColorWriteMask);
    const char *extensions[]={"VK_KHR_swapchain","VK_KHR_dedicated_allocation","VK_KHR_external_fence","VK_KHR_external_memory","VK_KHR_external_semaphore","VK_KHR_get_memory_requirements2","VK_KHR_image_format_list","VK_EXT_metal_objects","VK_KHR_descriptor_update_template","VK_KHR_image_format_list","VK_KHR_maintenance1","VK_KHR_maintenance2","VK_EXT_separate_stencil_usage","VK_KHR_swapchain_mutable_format","VK_KHR_dynamic_rendering","VK_KHR_dynamic_rendering_local_read","VK_KHR_depth_stencil_resolve","VK_KHR_create_renderpass2","VK_EXT_host_image_copy","VK_EXT_extended_dynamic_state","VK_EXT_extended_dynamic_state3","VK_EXT_sample_locations","VK_KHR_multiview","VK_KHR_portability_subset"};
    float priority=1;
    VkDeviceQueueCreateInfo queue={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueCount=1,.queueFamilyIndex=0,.pQueuePriorities=&priority};
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&multiview,
        .pEnabledFeatures=&core,.queueCreateInfoCount=1,.pQueueCreateInfos=&queue,
        .enabledExtensionCount=sizeof extensions/sizeof extensions[0],.ppEnabledExtensionNames=extensions};
    VkDevice device;
    r=vkCreateDevice(pd,&dc,0,&device);printf("original-request=%d\n",r);
    if(r==VK_SUCCESS)vkDestroyDevice(device,0);
    else assert(r==VK_ERROR_FEATURE_NOT_PRESENT);
    // Diagnostic only: isolate one bit. Production dispatch must not do this.
    state3.extendedDynamicState3ColorWriteMask=0;
    r=vkCreateDevice(pd,&dc,0,&device);printf("only-color-write-mask-disabled=%d\n",r);
    assert(r==VK_SUCCESS);vkDestroyDevice(device,0);
    state3.extendedDynamicState3ColorWriteMask=1;
    // Model the engine's disabled extension path: omit the extension and struct.
    state.pNext=NULL;
    const char *fallback[sizeof extensions/sizeof extensions[0]];uint32_t count=0;
    for(uint32_t i=0;i<dc.enabledExtensionCount;i++)
        if(strcmp(extensions[i],"VK_EXT_extended_dynamic_state3"))fallback[count++]=extensions[i];
    dc.enabledExtensionCount=count;dc.ppEnabledExtensionNames=fallback;
    r=vkCreateDevice(pd,&dc,0,&device);printf("engine-fallback-request-model=%d\n",r);
    assert(r==VK_SUCCESS);vkDestroyDevice(device,0);
    vkDestroyInstance(instance,0);
    return 0;
}
