// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
// Resolve the additive lookup through the real runtime and exercise its public
// validation/packed-view contract. Cache tests verify release-selection effects.
#define XR_USE_GRAPHICS_API_METAL
#define XR_NO_PROTOTYPES
#import <Metal/Metal.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/XR_MNDX_foveation_metal.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>

static void check(bool ok, const char *what) {
    if (!ok) throw std::runtime_error(what);
}
static void checked(XrResult result, const char *what) {
    if (XR_FAILED(result)) {
        fprintf(stderr, "%s: %d\n", what, result);
        throw std::runtime_error(what);
    }
}
int main() {
    @autoreleasepool {
        try {
            const char *path = getenv("MONADO_OPENXR_RUNTIME_PATH");
            check(path, "MONADO_OPENXR_RUNTIME_PATH required");
            void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
            check(library, "load runtime");
            auto negotiate = (PFN_xrNegotiateLoaderRuntimeInterface)dlsym(library, "xrNegotiateLoaderRuntimeInterface");
            check(negotiate, "negotiate available");
            XrNegotiateLoaderInfo loader{};
            loader.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
            loader.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
            loader.structSize = sizeof(loader);
            loader.minInterfaceVersion = loader.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
            loader.minApiVersion = loader.maxApiVersion = XR_CURRENT_API_VERSION;
            XrNegotiateRuntimeRequest request{};
            request.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
            request.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
            request.structSize = sizeof(request);
            checked(negotiate(&loader, &request), "negotiate");
            XrInstance instance = XR_NULL_HANDLE;
#define LOAD(name) PFN_##name name = nullptr; checked(request.getInstanceProcAddr(instance, #name, (PFN_xrVoidFunction *)&name), #name); check(name, #name)
            LOAD(xrEnumerateInstanceExtensionProperties);
            uint32_t count = 0;
            checked(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr), "extension count");
            std::vector<XrExtensionProperties> properties(count);
            for (auto &p : properties) p.type = XR_TYPE_EXTENSION_PROPERTIES;
            checked(xrEnumerateInstanceExtensionProperties(nullptr, count, &count, properties.data()), "extensions");
            bool version6 = false;
            for (const auto &p : properties)
                if (!strcmp(p.extensionName, XR_MNDX_FOVEATION_METAL_EXTENSION_NAME)) version6 = p.extensionVersion >= 6;
            check(version6, "Metal extension v6 advertised");
            LOAD(xrCreateInstance);
            const char *extensions[] = {XR_KHR_METAL_ENABLE_EXTENSION_NAME, XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME,
                XR_FB_FOVEATION_EXTENSION_NAME, XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME, XR_MNDX_FOVEATION_METAL_EXTENSION_NAME};
            XrInstanceCreateInfo ci{};
            ci.type = XR_TYPE_INSTANCE_CREATE_INFO;
            strcpy(ci.applicationInfo.applicationName, "threshold-lookup-probe");
            ci.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
            ci.enabledExtensionCount = sizeof(extensions) / sizeof(*extensions);
            ci.enabledExtensionNames = extensions;
            checked(xrCreateInstance(&ci, &instance), "create instance");
            LOAD(xrGetSystem); LOAD(xrGetMetalGraphicsRequirementsKHR); LOAD(xrCreateSession);
            LOAD(xrCreateSwapchain); LOAD(xrCreateFoveationProfileFB); LOAD(xrUpdateSwapchainFB);
            LOAD(xrLookupFoveationMetalAngularStateMNDX); LOAD(xrLookupFoveationMetalStateForExtentMNDX); LOAD(xrLookupFoveationMetalStateMNDX); LOAD(xrGetFoveationMetalStateMNDX);
            LOAD(xrDestroySwapchain); LOAD(xrDestroyFoveationProfileFB); LOAD(xrDestroySession); LOAD(xrDestroyInstance);
#undef LOAD
            XrSystemGetInfo si{}; si.type = XR_TYPE_SYSTEM_GET_INFO; si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
            XrSystemId system; checked(xrGetSystem(instance, &si, &system), "get system");
            XrGraphicsRequirementsMetalKHR req{}; req.type = XR_TYPE_GRAPHICS_REQUIREMENTS_METAL_KHR;
            checked(xrGetMetalGraphicsRequirementsKHR(instance, system, &req), "Metal requirements");
            id<MTLCommandQueue> queue = [(id<MTLDevice>)req.metalDevice newCommandQueue];
            check(queue, "Metal queue");
            XrGraphicsBindingMetalKHR binding{}; binding.type = XR_TYPE_GRAPHICS_BINDING_METAL_KHR; binding.commandQueue = queue;
            XrSessionCreateInfo sci{}; sci.type = XR_TYPE_SESSION_CREATE_INFO; sci.next = &binding; sci.systemId = system;
            XrSession session; checked(xrCreateSession(instance, &sci, &session), "create session");
            XrSwapchainCreateInfoFoveationFB fov{}; fov.type = XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB;
            XrSwapchainCreateInfo sw{}; sw.type = XR_TYPE_SWAPCHAIN_CREATE_INFO; sw.next = &fov;
            sw.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
            sw.format = MTLPixelFormatBGRA8Unorm; sw.sampleCount = sw.faceCount = sw.arraySize = sw.mipCount = 1;
            sw.width = sw.height = 512;
            XrSwapchain swapchain; checked(xrCreateSwapchain(session, &sw, &swapchain), "create swapchain");
            XrFoveationLevelProfileCreateInfoFB level{}; level.type = XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB;
            level.level = XR_FOVEATION_LEVEL_HIGH_FB; level.dynamic = XR_FOVEATION_DYNAMIC_DISABLED_FB;
            XrFoveationProfileCreateInfoFB fp{}; fp.type = XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB; fp.next = &level;
            XrFoveationProfileFB profile; checked(xrCreateFoveationProfileFB(session, &fp, &profile), "create profile");
            XrSwapchainStateFoveationFB update{}; update.type = XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB; update.profile = profile;
            checked(xrUpdateSwapchainFB(swapchain, (XrSwapchainStateBaseHeaderFB *)&update), "update policy");
            XrFoveationMetalViewMNDX view{}; view.imageRect.extent = {512, 512};
            XrFoveationMetalPackedStateMNDX packed{}; packed.type = XR_TYPE_FOVEATION_METAL_PACKED_STATE_MNDX;
            packed.viewCount = 1; packed.views = &view;
            XrFoveationMetalStateMNDX state{}; state.type = XR_TYPE_FOVEATION_METAL_STATE_MNDX; state.next = &packed;
            checked(xrLookupFoveationMetalStateMNDX(swapchain, 0, 0, &state), "packed lookup");
            check(state.foveationEnabled && state.rasterizationRateMap && state.physicalWidth < 512, "reduced map");
            check(packed.boundaryCount == 129 && packed.horizontalSampleCount > 0, "numeric recipe");
            id<MTLRasterizationRateMap> map = [(id<MTLRasterizationRateMap>)state.rasterizationRateMap retain];
            view.imageRect.extent.width = 513;
            check(xrLookupFoveationMetalStateMNDX(swapchain, 0, 0, &state) == XR_ERROR_VALIDATION_FAILURE, "invalid rect rejected");
            view.imageRect.extent.width = 512;
            checked(xrGetFoveationMetalStateMNDX(swapchain, 0, 0, &state), "legacy selecting query");
            check(map.screenSize.width == 512, "borrowed map survives selecting query");
            state.next = nullptr;
            checked(xrLookupFoveationMetalStateMNDX(swapchain, 1, 0, &state), "single-view lookup");
            check(state.foveationEnabled && state.rasterizationRateMap, "single-view map");
            state.next = &packed;
            view.imageRect.extent = {1024, 768};
            checked(xrLookupFoveationMetalStateForExtentMNDX(swapchain, 0, 0, 1024, 768, &state), "scene extent lookup");
            check([(id<MTLRasterizationRateMap>)state.rasterizationRateMap screenSize].width == 1024, "scene extent map");
            check(xrLookupFoveationMetalStateForExtentMNDX(swapchain, 0, 0, 0, 768, &state) == XR_ERROR_VALIDATION_FAILURE, "zero extent rejected");
            check(xrLookupFoveationMetalStateForExtentMNDX(swapchain, 0, 0, 16385, 768, &state) == XR_ERROR_VALIDATION_FAILURE, "excessive extent rejected");
            // v5 angular profiles borrow maps without selecting compositor reconstruction.
            XrFoveationMetalAngularProfileCreateInfoMNDX angular{};
            angular.type=XR_TYPE_FOVEATION_METAL_ANGULAR_PROFILE_CREATE_INFO_MNDX;
            angular.peripheralRate=.3f; angular.coreAngleDegrees=12; angular.transitionAngleDegrees=27; angular.gazeStepDegrees=2;
            fp.next=&angular;
            XrFoveationProfileFB angularProfile=XR_NULL_HANDLE;
            angular.gazeStepDegrees=0;
            check(xrCreateFoveationProfileFB(session,&fp,&angularProfile)==XR_ERROR_VALIDATION_FAILURE && !angularProfile,"invalid angular config rejected");
            angular.gazeStepDegrees=2; angular.eyeTracked=XR_TRUE;
            check(xrCreateFoveationProfileFB(session,&fp,&angularProfile)==XR_ERROR_FEATURE_UNSUPPORTED,"angular gaze requires META extension");
            angular.eyeTracked=XR_FALSE;
            checked(xrCreateFoveationProfileFB(session,&fp,&angularProfile),"create angular profile");
            update.profile=angularProfile;
            check(xrUpdateSwapchainFB(swapchain,(const XrSwapchainStateBaseHeaderFB *)&update)==XR_ERROR_FEATURE_UNSUPPORTED,"angular profile cannot select swapchain");
            XrFoveationMetalAngularLookupInfoMNDX ai{}; ai.type=XR_TYPE_FOVEATION_METAL_ANGULAR_LOOKUP_INFO_MNDX;
            ai.width=1024; ai.height=512;
            for(unsigned i=0;i<2;++i) { ai.views[i].imageRect={{(int32_t)i*512,0},{512,512}}; ai.views[i].fov={-.9f,.9f,.85f,-.85f}; }
            XrFoveationMetalAngularDiagnosticsMNDX diag{}; diag.type=XR_TYPE_FOVEATION_METAL_ANGULAR_DIAGNOSTICS_MNDX;
            state.next=&diag;
            check(xrLookupFoveationMetalAngularStateMNDX(profile,&ai,&state)==XR_ERROR_FEATURE_UNSUPPORTED,"ordinary profile is not angular");
            checked(xrLookupFoveationMetalAngularStateMNDX(angularProfile,&ai,&state),"angular fixed lookup");
            check(state.foveationEnabled && !diag.gazeValid && !diag.hasGaze && diag.buildCount==1,"angular fixed fallback");
            id<MTLRasterizationRateMap> angularMap=[(id<MTLRasterizationRateMap>)state.rasterizationRateMap retain];
            uint32_t revision=state.revision;
            ai.width=0;
            check(xrLookupFoveationMetalAngularStateMNDX(angularProfile,&ai,&state)==XR_ERROR_VALIDATION_FAILURE && state.rasterizationRateMap==angularMap,"angular failure preserves borrowed map");
            ai.width=1024;
            checked(xrLookupFoveationMetalAngularStateMNDX(angularProfile,&ai,&state),"angular cached lookup");
            check(state.revision==revision && state.rasterizationRateMap==angularMap && diag.buildCount==1,"angular cache hit");
            checked(xrDestroyFoveationProfileFB(angularProfile),"destroy angular profile");
            XrFoveationMetalAngularShapeCreateInfoMNDX shape{};
            shape.type=XR_TYPE_FOVEATION_METAL_ANGULAR_SHAPE_CREATE_INFO_MNDX;
            shape.shape=XR_FOVEATION_METAL_ANGULAR_SHAPE_GAUSSIAN_CLAMPED_MNDX; shape.sigmaDegrees=0;
            angular.next=&shape;
            check(xrCreateFoveationProfileFB(session,&fp,&angularProfile)==XR_ERROR_VALIDATION_FAILURE,"invalid Gaussian sigma rejected");
            for (int i=1;i<=3;++i) {
                shape.shape=(XrFoveationMetalAngularShapeMNDX)i; shape.sigmaDegrees=15;
                checked(xrCreateFoveationProfileFB(session,&fp,&angularProfile),"create selectable Gaussian profile");
                checked(xrLookupFoveationMetalAngularStateMNDX(angularProfile,&ai,&state),"lookup selectable Gaussian profile");
                check(state.foveationEnabled && diag.buildCount==1,"Gaussian map cached in profile");
                checked(xrDestroyFoveationProfileFB(angularProfile),"destroy Gaussian profile");
            }

            check(angularMap.screenSize.width==1024,"angular retained snapshot survives profile destruction");
            [angularMap release];
            checked(xrDestroySwapchain(swapchain), "destroy swapchain");
            checked(xrDestroyFoveationProfileFB(profile), "destroy profile");
            checked(xrDestroySession(session), "destroy session");
            checked(xrDestroyInstance(instance), "destroy instance");
            check(map.screenSize.width == 512, "retained snapshot survives swapchain destruction");
            [map release]; [queue release]; dlclose(library);
            puts("PASS: v6 selectable shapes and v5 angular profile/lookup/config/cache/lifetime and v4 API exposure, packed/single/scene-extent lookup, validation, v3 selection compatibility and retained snapshot");
            return 0;
        } catch (const std::exception &e) { fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
    }
}
