// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: LGPL-2.1-or-later
// Offscreen D3D11/OpenXR probe: Monado supplies the intermediate map; DXMT
// reconstructs an ordinary packed-stereo output at a different resolution.
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_NO_PROTOTYPES
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <vector>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define XR(x) do { XrResult r = (x); if (XR_FAILED(r)) { fprintf(stderr, "FAIL %s: %d\n", #x, r); return 1; } } while (0)
static ID3DBlob *compile(const char *source, const char *entry, const char *model) {
    ID3DBlob *blob = nullptr, *errors = nullptr;
    HRESULT hr = D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, entry, model, 0, 0, &blob, &errors);
    if (errors) { fprintf(stderr, "%s", (char *)errors->GetBufferPointer()); errors->Release(); }
    return SUCCEEDED(hr) ? blob : nullptr;
}
static unsigned recovered_failures = 0;
static int run() {
    const bool dynamic = getenv("TF_PROVIDER_DYNAMIC") != nullptr;
    const unsigned samples = getenv("TF_PROVIDER_SAMPLES") ? unsigned(atoi(getenv("TF_PROVIDER_SAMPLES"))) : 1;
    const bool depth = samples > 1 || getenv("TF_PROVIDER_DEPTH") != nullptr;
    CHECK(samples == 1 || samples == 2 || samples == 4);
    const bool timing = getenv("TF_PROVIDER_TIMING") != nullptr;
    const unsigned shader_iterations=getenv("TF_PROVIDER_SHADER_ITERATIONS")?unsigned(atoi(getenv("TF_PROVIDER_SHADER_ITERATIONS"))):0;
    const unsigned scene_draws=getenv("TF_PROVIDER_DRAWS")?unsigned(atoi(getenv("TF_PROVIDER_DRAWS"))):25;
    CHECK(shader_iterations<=256 && scene_draws>=1 && scene_draws<=1000);

    const unsigned frames = dynamic ? 105 : 65;
    HMODULE runtime = LoadLibraryA("wineopenxr.dll"); CHECK(runtime);
    auto gipa = (PFN_xrGetInstanceProcAddr)GetProcAddress(runtime, "xrGetInstanceProcAddr"); CHECK(gipa);
    PFN_xrCreateInstance create = nullptr; XR(gipa(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction *)&create));
    const char *extension = XR_KHR_D3D11_ENABLE_EXTENSION_NAME;
    XrInstanceCreateInfo ci = {XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy(ci.applicationInfo.applicationName, "Monado-scene-map-probe"); ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = 1; ci.enabledExtensionNames = &extension;
    XrInstance instance; XR(create(&ci, &instance));
#define LOAD(n) PFN_##n n = nullptr; XR(gipa(instance, #n, (PFN_xrVoidFunction *)&n)); CHECK(n)
    LOAD(xrGetSystem); LOAD(xrGetD3D11GraphicsRequirementsKHR); LOAD(xrCreateSession); LOAD(xrPollEvent);
    LOAD(xrBeginSession); LOAD(xrCreateReferenceSpace); LOAD(xrCreateSwapchain); LOAD(xrEnumerateSwapchainImages);
    LOAD(xrWaitFrame); LOAD(xrBeginFrame); LOAD(xrAcquireSwapchainImage); LOAD(xrWaitSwapchainImage);
    LOAD(xrReleaseSwapchainImage); LOAD(xrLocateViews); LOAD(xrEndFrame);
    LOAD(xrDestroySwapchain); LOAD(xrDestroySpace); LOAD(xrDestroySession); LOAD(xrDestroyInstance);
#undef LOAD
    XrSystemGetInfo si = {XR_TYPE_SYSTEM_GET_INFO}; si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system; XR(xrGetSystem(instance, &si, &system));
    XrGraphicsRequirementsD3D11KHR req = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    XR(xrGetD3D11GraphicsRequirementsKHR(instance, system, &req));
    ID3D11Device *device = nullptr; ID3D11DeviceContext *context = nullptr;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)));
    XrGraphicsBindingD3D11KHR binding = {XR_TYPE_GRAPHICS_BINDING_D3D11_KHR}; binding.device = device;
    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO}; sci.next = &binding; sci.systemId = system;
    XrSession session; XR(xrCreateSession(instance, &sci, &session));
    bool ready = false;
    for (unsigned i = 0; i < 500 && !ready; ++i) {
        XrEventDataBuffer event = {XR_TYPE_EVENT_DATA_BUFFER}; XrResult result = xrPollEvent(instance, &event); CHECK(XR_SUCCEEDED(result));
        if (result == XR_SUCCESS && event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
            ready = ((XrEventDataSessionStateChanged *)&event)->state == XR_SESSION_STATE_READY;
        if (!ready) Sleep(10);
    }
    CHECK(ready);
    XrSessionBeginInfo begin = {XR_TYPE_SESSION_BEGIN_INFO}; begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XR(xrBeginSession(session, &begin));
    XrReferenceSpaceCreateInfo rs = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO}; rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL; rs.poseInReferenceSpace.orientation.w = 1;
    XrSpace space; XR(xrCreateReferenceSpace(session, &rs, &space));
    XrSwapchainCreateInfo sw = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sw.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    sw.format = DXGI_FORMAT_R8G8B8A8_UNORM; sw.width = 1024; sw.height = 512; sw.sampleCount = sw.faceCount = sw.arraySize = sw.mipCount = 1;
    XrSwapchain swap; XR(xrCreateSwapchain(session, &sw, &swap));
    uint32_t count = 0; XR(xrEnumerateSwapchainImages(swap, 0, &count, nullptr));
    std::vector<XrSwapchainImageD3D11KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    XR(xrEnumerateSwapchainImages(swap, count, &count, (XrSwapchainImageBaseHeader *)images.data()));
    const char *hlsl = "Texture2D<float4> scene:register(t0);SamplerState linear_sampler:register(s0);"
        "struct V{float4 p:SV_Position;float2 uv:TEXCOORD;};"
        "V vs(uint i:SV_VertexID){V v;float2 p=float2(i==2?3:-1,i==1?3:-1);v.p=float4(p,0,1);v.uv=float2((p.x+1)*.5,(1-p.y)*.5);return v;}"
        "cbuffer Dimensions:register(b0){float4 shape;}float4 ps_scene(V v):SV_Target{return float4(v.p.xy/shape.xy,.25,1);}"
        "float4 ps_output(V v):SV_Target{return scene.Sample(linear_sampler,v.uv);}";
    if (shader_iterations) hlsl = "Texture2D<float4> scene:register(t0);SamplerState linear_sampler:register(s0);"
        "struct V{float4 p:SV_Position;float2 uv:TEXCOORD;};"
        "V vs(uint i:SV_VertexID){V v;float2 p=float2(i==2?3:-1,i==1?3:-1);v.p=float4(p,0,1);v.uv=float2((p.x+1)*.5,(1-p.y)*.5);return v;}"
        "cbuffer Dimensions:register(b0){float4 shape;}float4 ps_scene(V v):SV_Target{"
        "float value=dot(v.p.xy/shape.xy,float2(.37,.71));"
        "[loop] for(uint i=0;i<(uint)shape.z;++i)value=frac(sin(value*1.7+i*.01)*43758.5453);"
        "return float4(v.p.xy/shape.xy+value*.001,.25,1);}"
        "float4 ps_output(V v):SV_Target{return scene.Sample(linear_sampler,v.uv);}";
    ID3DBlob *vs = compile(hlsl, "vs", "vs_5_0"), *ps1 = compile(hlsl, "ps_scene", "ps_5_0"), *ps2 = compile(hlsl, "ps_output", "ps_5_0"); CHECK(vs && ps1 && ps2);
    ID3D11VertexShader *vertex; ID3D11PixelShader *scene_ps, *output_ps;
    CHECK(SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)));
    CHECK(SUCCEEDED(device->CreatePixelShader(ps1->GetBufferPointer(), ps1->GetBufferSize(), nullptr, &scene_ps)));
    CHECK(SUCCEEDED(device->CreatePixelShader(ps2->GetBufferPointer(), ps2->GetBufferSize(), nullptr, &output_ps)));
    vs->Release(); ps1->Release(); ps2->Release();
    unsigned scene_width = 768, scene_height = 384;
    ID3D11Texture2D *scene = nullptr, *multisample = nullptr, *depth_texture = nullptr;
    ID3D11RenderTargetView *scene_rtv = nullptr, *draw_rtv = nullptr;
    ID3D11ShaderResourceView *scene_srv = nullptr;
    ID3D11DepthStencilView *dsv = nullptr;
    auto release_scene = [&]() {
        ID3D11ShaderResourceView *none = nullptr; context->PSSetShaderResources(0, 1, &none);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        if (draw_rtv && draw_rtv != scene_rtv) draw_rtv->Release();
        if (dsv) dsv->Release(); if (depth_texture) depth_texture->Release();
        if (multisample) multisample->Release();
        if (scene_srv) scene_srv->Release(); if (scene_rtv) scene_rtv->Release(); if (scene) scene->Release();
        scene = multisample = depth_texture = nullptr; scene_rtv = draw_rtv = nullptr; scene_srv = nullptr; dsv = nullptr;
    };
    auto create_scene = [&]() -> HRESULT {
        D3D11_TEXTURE2D_DESC td = {}; td.Width = scene_width; td.Height = scene_height;
        td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = device->CreateTexture2D(&td, nullptr, &scene); if (FAILED(hr)) return hr;
        hr = device->CreateRenderTargetView(scene, nullptr, &scene_rtv); if (FAILED(hr)) return hr;
        hr = device->CreateShaderResourceView(scene, nullptr, &scene_srv); if (FAILED(hr)) return hr;
        draw_rtv = scene_rtv;
        if (samples > 1) {
            td.SampleDesc.Count = samples; td.BindFlags = D3D11_BIND_RENDER_TARGET;
            hr = device->CreateTexture2D(&td, nullptr, &multisample); if (FAILED(hr)) return hr;
            hr = device->CreateRenderTargetView(multisample, nullptr, &draw_rtv); if (FAILED(hr)) return hr;
        }
        if (depth) {
            td.SampleDesc.Count = samples; td.Format = DXGI_FORMAT_D32_FLOAT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            hr = device->CreateTexture2D(&td, nullptr, &depth_texture); if (FAILED(hr)) return hr;
            hr = device->CreateDepthStencilView(depth_texture, nullptr, &dsv); if (FAILED(hr)) return hr;
        }
        return S_OK;
    };
    CHECK(SUCCEEDED(create_scene()));
    D3D11_TEXTURE2D_DESC td = {}; td.Width = 1024; td.Height = 512; td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *staging; CHECK(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &staging)));
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer *dimensions; CHECK(SUCCEEDED(device->CreateBuffer(&bd, nullptr, &dimensions)));
    context->PSSetConstantBuffers(0, 1, &dimensions);
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = 100;
    ID3D11SamplerState *sampler; CHECK(SUCCEEDED(device->CreateSamplerState(&sd, &sampler)));
    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *raster; CHECK(SUCCEEDED(device->CreateRasterizerState(&rd, &raster)));
    context->RSSetState(raster); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); context->VSSetShader(vertex, nullptr, 0);
    ID3D11Query *disjoint = nullptr;
    std::vector<ID3D11Query *> starts(frames), ends(frames);
    LARGE_INTEGER frequency; QueryPerformanceFrequency(&frequency);
    std::vector<double> acquire_us(frames);
    if (timing) {
        D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        CHECK(SUCCEEDED(device->CreateQuery(&qd, &disjoint)));
        qd.Query = D3D11_QUERY_TIMESTAMP;
        for (unsigned i = 0; i < frames; ++i) {
            CHECK(SUCCEEDED(device->CreateQuery(&qd, &starts[i])));
            CHECK(SUCCEEDED(device->CreateQuery(&qd, &ends[i])));
        }
        context->Begin(disjoint);
    }
    unsigned checked_pixels = 0; double max_error = 0;
    for (unsigned frame = 0; frame < frames; ++frame) {
        XrFrameWaitInfo wi = {XR_TYPE_FRAME_WAIT_INFO}; XrFrameState fs = {XR_TYPE_FRAME_STATE}; XR(xrWaitFrame(session, &wi, &fs));
        XrFrameBeginInfo bi = {XR_TYPE_FRAME_BEGIN_INFO}; XR(xrBeginFrame(session, &bi));
        uint32_t index = 0xdeadbeef; XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        LARGE_INTEGER before, after; QueryPerformanceCounter(&before);
        XrResult acquired = xrAcquireSwapchainImage(swap, &ai, &index);
        QueryPerformanceCounter(&after);
        acquire_us[frame] = 1000000.0 * (after.QuadPart - before.QuadPart) / frequency.QuadPart;
        if (XR_FAILED(acquired)) {
            const char *fault = getenv("TF_PROVIDER_FAULT");
            CHECK(fault && (!strcmp(fault, "lookup-error") || !strcmp(fault, "invalid-map")));
            CHECK(acquired == (!strcmp(fault, "lookup-error") ? XR_ERROR_RUNTIME_FAILURE : XR_ERROR_GRAPHICS_DEVICE_INVALID));
            CHECK(index == 0xdeadbeef);
            CHECK(recovered_failures++ < 2);
            XR(xrAcquireSwapchainImage(swap, &ai, &index));
            puts("PASS failed provider acquire preserves index and retry succeeds");
        }
        CHECK(index < images.size());
        XrSwapchainImageWaitInfo wait = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wait.timeout = 5000000000LL; XR(xrWaitSwapchainImage(swap, &wait));
        if (dynamic && frame == 45) {
            release_scene(); scene_width = 640; scene_height = 320;
            CHECK(SUCCEEDED(create_scene()));
            puts("PROBE scene resized to 640x320");
        }
        float shape[4] = {float(scene_width), float(scene_height), float(shader_iterations), 0};
        context->UpdateSubresource(dimensions, 0, nullptr, shape, 0, 0);
        if (timing) context->End(starts[frame]);
        ID3D11ShaderResourceView *none = nullptr; context->PSSetShaderResources(0, 1, &none);
        if (dsv) context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
        context->OMSetRenderTargets(1, &draw_rtv, dsv); context->PSSetShader(scene_ps, nullptr, 0);
        D3D11_VIEWPORT viewport = {0, 0, float(scene_width), float(scene_height), 0, 1}; context->RSSetViewports(1, &viewport);
        // Exercise DXMT's actual scene-size report and the bridge's 30-frame hysteresis.
        for (unsigned i = 0; i < scene_draws; ++i) context->Draw(3, 0);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        if (multisample) context->ResolveSubresource(scene, 0, multisample, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        ID3D11RenderTargetView *output; CHECK(SUCCEEDED(device->CreateRenderTargetView(images[index].texture, nullptr, &output)));
        context->OMSetRenderTargets(1, &output, nullptr); context->PSSetShader(output_ps, nullptr, 0);
        viewport.Width = 1024; viewport.Height = 512; context->RSSetViewports(1, &viewport);
        context->PSSetShaderResources(0, 1, &scene_srv); context->PSSetSamplers(0, 1, &sampler); context->Draw(3, 0);
        context->OMSetRenderTargets(0, nullptr, nullptr); output->Release();
        if (timing) context->End(ends[frame]);
        // Timing mode keeps frames asynchronous; only the last frame is read
        // back. Query results are collected after all frames are submitted.
        if (!timing || frame + 1 == frames) {
        context->CopyResource(staging, images[index].texture);
        D3D11_MAPPED_SUBRESOURCE mapped; CHECK(SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)));
        for (unsigned y : {32u, 128u, 256u, 384u, 480u}) for (unsigned x : {32u, 192u, 384u, 512u, 768u, 992u}) {
            const unsigned char *p = (const unsigned char *)mapped.pData + y * mapped.RowPitch + x * 4;
            double error = fmax(fabs(p[0] / 255.0 - (x + .5) / 1024), fabs(p[1] / 255.0 - (y + .5) / 512));
            max_error = fmax(max_error, error); CHECK(error <= 4.0 / 255); ++checked_pixels;
        }
        context->Unmap(staging, 0);
        }
        XrSwapchainImageReleaseInfo release = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO}; XR(xrReleaseSwapchainImage(swap, &release));
        XrViewLocateInfo locate = {XR_TYPE_VIEW_LOCATE_INFO}; locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locate.displayTime = fs.predictedDisplayTime; locate.space = space;
        XrViewState viewstate = {XR_TYPE_VIEW_STATE}; XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; uint32_t n;
        XR(xrLocateViews(session, &locate, &viewstate, 2, &n, views)); CHECK(n == 2);
        XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        for (unsigned eye = 0; eye < 2; ++eye) {
            pv[eye].pose = views[eye].pose; pv[eye].fov = views[eye].fov; pv[eye].subImage.swapchain = swap;
            if (const char *text=getenv("TF_PROVIDER_PROJECTION_FOVS")) {
                float f[8];
                CHECK(sscanf(text,"%f,%f,%f,%f,%f,%f,%f,%f",&f[0],&f[1],&f[2],&f[3],&f[4],&f[5],&f[6],&f[7])==8);
                pv[eye].fov={f[eye*4],f[eye*4+1],f[eye*4+2],f[eye*4+3]};
            }

            pv[eye].subImage.imageRect = {{int(eye * 512), 0}, {512, 512}};
        }
        XrCompositionLayerProjection projection = {XR_TYPE_COMPOSITION_LAYER_PROJECTION}; projection.space = space; projection.viewCount = 2; projection.views = pv;
        const XrCompositionLayerBaseHeader *layer = (XrCompositionLayerBaseHeader *)&projection;
        XrFrameEndInfo end = {XR_TYPE_FRAME_END_INFO}; end.displayTime = fs.predictedDisplayTime; end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        end.layerCount = 1; end.layers = &layer; XR(xrEndFrame(session, &end));
    }
    if (timing) {
        context->End(disjoint); context->Flush();
        auto data = [&](ID3D11Query *query, void *out, UINT size) {
            for (unsigned i = 0; i < 5000; ++i) {
                HRESULT hr = context->GetData(query, out, size, 0);
                if (hr == S_OK) return true;
                if (FAILED(hr)) return false;
                Sleep(1);
            }
            return false;
        };
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT info = {};
        CHECK(data(disjoint, &info, sizeof(info)) && !info.Disjoint && info.Frequency);
        for (unsigned i = 0; i < frames; ++i) {
            UINT64 a = 0, b = 0;
            CHECK(data(starts[i], &a, sizeof(a)) && data(ends[i], &b, sizeof(b)) && b > a);
            printf("PROBE_TIMING frame=%u gpu_us=%.3f acquire_us=%.3f\n", i, 1000000.0 * double(b - a) / info.Frequency, acquire_us[i]);
            starts[i]->Release(); ends[i]->Release();
        }
        disjoint->Release();
    }
    XR(xrDestroySwapchain(swap)); XR(xrDestroySpace(space)); XR(xrDestroySession(session)); XR(xrDestroyInstance(instance));
    context->ClearState(); sampler->Release(); raster->Release(); vertex->Release(); scene_ps->Release(); output_ps->Release();
    staging->Release(); dimensions->Release(); release_scene(); context->Release(); device->Release(); FreeLibrary(runtime);
    printf("PASS DXMT Monado scene=768x384 output=1024x512 frames=%u samples=%u max_error=%.6f depth=%u msaa=%u dynamic=%u\n", frames, checked_pixels, max_error, depth, samples, dynamic);
    return 0;
}
int main() { for (unsigned i = 0; i < 2; ++i) { int r = run(); if (r) return r; } const char *fault = getenv("TF_PROVIDER_FAULT");
    if (fault && (!strcmp(fault, "lookup-error") || !strcmp(fault, "invalid-map"))) CHECK(recovered_failures == 2);
    puts("PASS provider session recreation"); return 0; }
