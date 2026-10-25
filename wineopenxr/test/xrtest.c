/*
 * xrtest.exe: an OpenXR D3D12/D3D11 test for wineopenxr on prospero-win.
 * Goes through Khronos' openxr_loader.dll like a game (registry ->
 * wineopenxr64.json -> wineopenxr.dll), runs a session for N seconds and
 * draws, in each eye, a colour (red left, blue right, pulsing) and a white
 * square fixed in the world 2 m ahead of where the session started: if
 * tracking and stereo work, the square stays put and fuses into one.
 *
 *   xrtest.exe [d3d12|d3d11] [seconds]
 * Log: stdout and C:\xrtest.log.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D12
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

static FILE *logf_;
static void say(const char *format, ...)
{
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    printf("xrtest: %s\n", line);
    fflush(stdout);
    if (logf_) {
        fprintf(logf_, "%s\n", line);
        fflush(logf_);
    }
}

#define CHECK(x)                                                         \
    do {                                                                 \
        XrResult r_ = (x);                                               \
        if (XR_FAILED(r_)) {                                             \
            say("FAILED %s -> %d (line %d)", #x, (int)r_, __LINE__);     \
            return 1;                                                    \
        }                                                                \
    } while (0)

enum { MAX_IMAGES = 8 };
static int use12 = 1;
static XrInstance instance;
static XrSession session;
static XrSpace space;
static XrViewConfigurationView views[2];
static XrSwapchain chains[2];
static uint32_t image_count[2];
static int64_t format;

/* D3D12 */
static ID3D12Device *dev12;
static ID3D12CommandQueue *queue12;
static ID3D12CommandAllocator *alloc12;
static ID3D12GraphicsCommandList *list12;
static ID3D12DescriptorHeap *rtv_heap;
static UINT rtv_size;
static ID3D12Fence *fence;
static UINT64 fence_value;
static HANDLE fence_event;
static XrSwapchainImageD3D12KHR images12[2][MAX_IMAGES];
/* D3D11 */
static ID3D11Device *dev11;
static ID3D11DeviceContext *ctx11;
static XrSwapchainImageD3D11KHR images11[2][MAX_IMAGES];
static ID3D11RenderTargetView *rtv11[2][MAX_IMAGES];

static void quat_rotate_inv(XrQuaternionf q, XrVector3f v, XrVector3f *out)
{
    /* conj(q) * v * q */
    float x = -q.x, y = -q.y, z = -q.z, w = q.w;
    float tx = 2 * (y * v.z - z * v.y), ty = 2 * (z * v.x - x * v.z), tz = 2 * (x * v.y - y * v.x);
    out->x = v.x + w * tx + (y * tz - z * ty);
    out->y = v.y + w * ty + (z * tx - x * tz);
    out->z = v.z + w * tz + (x * ty - y * tx);
}

/* Where the world point (0, 0, -2) lands in an eye, in pixels; 0 if behind. */
static int project(const XrView *view, uint32_t w, uint32_t h, LONG *px, LONG *py)
{
    XrVector3f p = {0.0f - view->pose.position.x, 0.0f - view->pose.position.y, -2.0f - view->pose.position.z}, v;
    quat_rotate_inv(view->pose.orientation, p, &v);
    if (v.z >= -0.1f)
        return 0;
    float tx = v.x / -v.z, ty = v.y / -v.z;
    float l = tanf(view->fov.angleLeft), r = tanf(view->fov.angleRight);
    float u = tanf(view->fov.angleUp), d = tanf(view->fov.angleDown);
    *px = (LONG)((tx - l) / (r - l) * (float)w);
    *py = (LONG)((u - ty) / (u - d) * (float)h);
    return 1;
}

static int init_d3d(LUID luid)
{
    IDXGIFactory1 *factory;
    IDXGIAdapter1 *adapter = NULL, *a;
    DXGI_ADAPTER_DESC1 desc;
    CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory);
    for (UINT i = 0; IDXGIFactory1_EnumAdapters1(factory, i, &a) == S_OK; i++) {
        IDXGIAdapter1_GetDesc1(a, &desc);
        if (!memcmp(&desc.AdapterLuid, &luid, sizeof luid)) {
            adapter = a;
            break;
        }
        IDXGIAdapter1_Release(a);
    }
    if (!adapter) {
        say("no DXGI adapter with the runtime's LUID; using the first");
        IDXGIFactory1_EnumAdapters1(factory, 0, &adapter);
    }
    IDXGIAdapter1_GetDesc1(adapter, &desc);
    say("adapter: %ls", desc.Description);
    if (use12) {
        D3D12_COMMAND_QUEUE_DESC qd = {D3D12_COMMAND_LIST_TYPE_DIRECT};
        D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2 * MAX_IMAGES};
        HRESULT hr = D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev12);
        if (FAILED(hr)) {
            say("D3D12CreateDevice failed %#lx", hr);
            return 1;
        }
        ID3D12Device_CreateCommandQueue(dev12, &qd, &IID_ID3D12CommandQueue, (void **)&queue12);
        ID3D12Device_CreateCommandAllocator(dev12, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                            (void **)&alloc12);
        ID3D12Device_CreateCommandList(dev12, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc12, NULL,
                                       &IID_ID3D12GraphicsCommandList, (void **)&list12);
        ID3D12GraphicsCommandList_Close(list12);
        ID3D12Device_CreateDescriptorHeap(dev12, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtv_heap);
        rtv_size = ID3D12Device_GetDescriptorHandleIncrementSize(dev12, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        ID3D12Device_CreateFence(dev12, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence);
        fence_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    } else {
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, &fl, 1,
                                       D3D11_SDK_VERSION, &dev11, NULL, &ctx11);
        if (FAILED(hr)) {
            say("D3D11CreateDevice failed %#lx", hr);
            return 1;
        }
    }
    IDXGIAdapter1_Release(adapter);
    IDXGIFactory1_Release(factory);
    return 0;
}

static D3D12_CPU_DESCRIPTOR_HANDLE rtv12(int eye, uint32_t i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtv_heap);
    h.ptr += (SIZE_T)(eye * MAX_IMAGES + i) * rtv_size;
    return h;
}

static void draw(int eye, uint32_t index, const XrView *view, float t)
{
    const uint32_t w = views[eye].recommendedImageRectWidth, h = views[eye].recommendedImageRectHeight;
    float pulse = 0.35f + 0.25f * sinf(t * 3.0f);
    float color[4] = {eye ? 0.05f : pulse, 0.05f, eye ? pulse : 0.05f, 1.0f};
    float white[4] = {1, 1, 1, 1};
    LONG x = 0, y = 0;
    D3D12_RECT rect;
    int visible = project(view, w, h, &x, &y);
    LONG half = (LONG)(w / 24);
    rect.left = x - half;
    rect.right = x + half;
    rect.top = y - half;
    rect.bottom = y + half;
    if (use12) {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv12(eye, index);
        ID3D12CommandAllocator_Reset(alloc12);
        ID3D12GraphicsCommandList_Reset(list12, alloc12, NULL);
        ID3D12GraphicsCommandList_ClearRenderTargetView(list12, rtv, color, 0, NULL);
        if (visible)
            ID3D12GraphicsCommandList_ClearRenderTargetView(list12, rtv, white, 1, &rect);
        ID3D12GraphicsCommandList_Close(list12);
        ID3D12CommandQueue_ExecuteCommandLists(queue12, 1, (ID3D12CommandList **)&list12);
        ID3D12CommandQueue_Signal(queue12, fence, ++fence_value);
        ID3D12Fence_SetEventOnCompletion(fence, fence_value, fence_event);
        WaitForSingleObject(fence_event, 1000);
    } else {
        ID3D11DeviceContext_ClearRenderTargetView(ctx11, rtv11[eye][index], color);
        if (visible) {
            ID3D11DeviceContext1 *ctx1;
            if (SUCCEEDED(ID3D11DeviceContext_QueryInterface(ctx11, &IID_ID3D11DeviceContext1, (void **)&ctx1))) {
                ID3D11DeviceContext1_ClearView(ctx1, (ID3D11View *)rtv11[eye][index], white, (D3D11_RECT *)&rect, 1);
                ID3D11DeviceContext1_Release(ctx1);
            }
        }
    }
}

int main(int argc, char **argv)
{
    const char *exts[2] = {NULL, XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME};
    XrInstanceCreateInfo ici = {XR_TYPE_INSTANCE_CREATE_INFO};
    XrSystemGetInfo sgi = {XR_TYPE_SYSTEM_GET_INFO};
    XrSystemId system;
    XrSystemProperties props = {XR_TYPE_SYSTEM_PROPERTIES};
    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    XrGraphicsBindingD3D12KHR b12 = {XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
    XrGraphicsBindingD3D11KHR b11 = {XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    XrReferenceSpaceCreateInfo rsci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    uint32_t n;
    int64_t fmts[64];
    int seconds = 60, running = 0, quit = 0;
    unsigned frames = 0, rendered = 0;
    LARGE_INTEGER freq, start, now, last;
    PFN_xrConvertWin32PerformanceCounterToTimeKHR to_time = NULL;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;

    if (argc > 1 && !strcmp(argv[1], "d3d11")) use12 = 0;
    if (argc > 2) seconds = atoi(argv[2]);
    logf_ = fopen("C:\\xrtest.log", "w");
    say("start: %s, %d s", use12 ? "D3D12" : "D3D11", seconds);

    exts[0] = use12 ? XR_KHR_D3D12_ENABLE_EXTENSION_NAME : XR_KHR_D3D11_ENABLE_EXTENSION_NAME;
    ici.enabledExtensionCount = 2;
    ici.enabledExtensionNames = exts;
    strcpy(ici.applicationInfo.applicationName, "xrtest");
    ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    CHECK(xrEnumerateInstanceExtensionProperties(NULL, 0, &n, NULL));
    say("runtime has %u extensions", n);
    CHECK(xrCreateInstance(&ici, &instance));
    {
        XrInstanceProperties ip = {XR_TYPE_INSTANCE_PROPERTIES};
        xrGetInstanceProperties(instance, &ip);
        say("runtime: %s %u.%u.%u", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion),
            XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion));
    }
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    CHECK(xrGetSystem(instance, &sgi, &system));
    CHECK(xrGetSystemProperties(instance, system, &props));
    say("system: %s, max %ux%u, %u layers", props.systemName, props.graphicsProperties.maxSwapchainImageWidth,
        props.graphicsProperties.maxSwapchainImageHeight, props.graphicsProperties.maxLayerCount);
    xrGetInstanceProcAddr(instance, "xrConvertWin32PerformanceCounterToTimeKHR", (PFN_xrVoidFunction *)&to_time);

    if (use12) {
        PFN_xrGetD3D12GraphicsRequirementsKHR req_fn;
        XrGraphicsRequirementsD3D12KHR req = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
        CHECK(xrGetInstanceProcAddr(instance, "xrGetD3D12GraphicsRequirementsKHR", (PFN_xrVoidFunction *)&req_fn));
        CHECK(req_fn(instance, system, &req));
        if (init_d3d(req.adapterLuid)) return 1;
        b12.device = dev12;
        b12.queue = queue12;
        sci.next = &b12;
    } else {
        PFN_xrGetD3D11GraphicsRequirementsKHR req_fn;
        XrGraphicsRequirementsD3D11KHR req = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
        CHECK(xrGetInstanceProcAddr(instance, "xrGetD3D11GraphicsRequirementsKHR", (PFN_xrVoidFunction *)&req_fn));
        CHECK(req_fn(instance, system, &req));
        if (init_d3d(req.adapterLuid)) return 1;
        b11.device = dev11;
        sci.next = &b11;
    }
    sci.systemId = system;
    CHECK(xrCreateSession(instance, &sci, &session));
    say("session created");
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace.orientation.w = 1.0f;
    CHECK(xrCreateReferenceSpace(session, &rsci, &space));

    n = 2;
    views[0].type = views[1].type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
    CHECK(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, views));
    CHECK(xrEnumerateSwapchainFormats(session, 64, &n, fmts));
    format = fmts[0];
    for (uint32_t i = 0; i < n; i++)
        if (fmts[i] == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) format = fmts[i];
    say("eye %ux%u, %u formats, using %lld", views[0].recommendedImageRectWidth,
        views[0].recommendedImageRectHeight, n, (long long)format);
    for (int e = 0; e < 2; e++) {
        XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
        ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        ci.format = format;
        ci.sampleCount = 1;
        ci.width = views[e].recommendedImageRectWidth;
        ci.height = views[e].recommendedImageRectHeight;
        ci.faceCount = ci.arraySize = ci.mipCount = 1;
        CHECK(xrCreateSwapchain(session, &ci, &chains[e]));
        CHECK(xrEnumerateSwapchainImages(chains[e], 0, &image_count[e], NULL));
        if (image_count[e] > MAX_IMAGES) return 1;
        for (uint32_t i = 0; i < image_count[e]; i++) {
            images12[e][i].type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
            images11[e][i].type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
        }
        CHECK(xrEnumerateSwapchainImages(chains[e], image_count[e], &image_count[e],
                                         use12 ? (XrSwapchainImageBaseHeader *)images12[e]
                                               : (XrSwapchainImageBaseHeader *)images11[e]));
        for (uint32_t i = 0; i < image_count[e]; i++) {
            if (use12) {
                D3D12_RENDER_TARGET_VIEW_DESC rd = {0};
                rd.Format = (DXGI_FORMAT)format;
                rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                ID3D12Device_CreateRenderTargetView(dev12, images12[e][i].texture, &rd, rtv12(e, i));
            } else {
                D3D11_RENDER_TARGET_VIEW_DESC rd = {0};
                rd.Format = (DXGI_FORMAT)format;
                rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                if (FAILED(ID3D11Device_CreateRenderTargetView(dev11, (ID3D11Resource *)images11[e][i].texture, &rd,
                                                               &rtv11[e][i]))) {
                    say("CreateRenderTargetView failed");
                    return 1;
                }
            }
        }
        say("swapchain %d: %u images", e, image_count[e]);
    }

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    last = start;
    while (!quit) {
        XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(instance, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                state = ((XrEventDataSessionStateChanged *)&ev)->state;
                say("state %d", (int)state);
                if (state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    CHECK(xrBeginSession(session, &bi));
                    running = 1;
                } else if (state == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(session);
                    running = 0;
                } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
                    quit = 1;
                }
            } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                quit = 1;
            }
            ev.type = XR_TYPE_EVENT_DATA_BUFFER;
        }
        QueryPerformanceCounter(&now);
        double t = (double)(now.QuadPart - start.QuadPart) / (double)freq.QuadPart;
        if (t > seconds && running) {
            static int asked;
            if (!asked++) {
                say("requesting exit after %u frames (%u rendered)", frames, rendered);
                xrRequestExitSession(session);
            }
        }
        if (!running) {
            Sleep(10);
            if (t > seconds + 20) break;
            continue;
        }
        XrFrameState fs = {XR_TYPE_FRAME_STATE};
        CHECK(xrWaitFrame(session, NULL, &fs));
        CHECK(xrBeginFrame(session, NULL));
        XrView v[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        XrViewLocateInfo li = {XR_TYPE_VIEW_LOCATE_INFO};
        XrViewState vs = {XR_TYPE_VIEW_STATE};
        XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                  {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        XrCompositionLayerProjection layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        const XrCompositionLayerBaseHeader *layers[1] = {(XrCompositionLayerBaseHeader *)&layer};
        XrFrameEndInfo fe = {XR_TYPE_FRAME_END_INFO};
        li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        li.displayTime = fs.predictedDisplayTime;
        li.space = space;
        n = 2;
        fe.displayTime = fs.predictedDisplayTime;
        fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        if (fs.shouldRender && XR_SUCCEEDED(xrLocateViews(session, &li, &vs, 2, &n, v))) {
            for (int e = 0; e < 2; e++) {
                uint32_t index;
                XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wi.timeout = XR_INFINITE_DURATION;
                CHECK(xrAcquireSwapchainImage(chains[e], NULL, &index));
                CHECK(xrWaitSwapchainImage(chains[e], &wi));
                draw(e, index, &v[e], (float)t);
                CHECK(xrReleaseSwapchainImage(chains[e], NULL));
                pv[e].pose = v[e].pose;
                pv[e].fov = v[e].fov;
                pv[e].subImage.swapchain = chains[e];
                pv[e].subImage.imageRect.extent.width = (int32_t)views[e].recommendedImageRectWidth;
                pv[e].subImage.imageRect.extent.height = (int32_t)views[e].recommendedImageRectHeight;
            }
            layer.space = space;
            layer.viewCount = 2;
            layer.views = pv;
            fe.layerCount = 1;
            fe.layers = layers;
            rendered++;
        }
        CHECK(xrEndFrame(session, &fe));
        frames++;
        if ((double)(now.QuadPart - last.QuadPart) / (double)freq.QuadPart >= 2.0) {
            XrTime xt = 0;
            if (to_time) to_time(instance, &now, &xt);
            say("t=%.1f frames %u rendered %u state %d head (%.2f %.2f %.2f) q(%.2f %.2f %.2f %.2f) "
                "predicted %lld qpc->xr %lld",
                t, frames, rendered, (int)state, v[0].pose.position.x, v[0].pose.position.y, v[0].pose.position.z,
                v[0].pose.orientation.x, v[0].pose.orientation.y, v[0].pose.orientation.z, v[0].pose.orientation.w,
                (long long)fs.predictedDisplayTime, (long long)xt);
            last = now;
        }
    }
    say("done: %u frames, %u rendered", frames, rendered);
    for (int e = 0; e < 2; e++) xrDestroySwapchain(chains[e]);
    xrDestroySpace(space);
    xrDestroySession(session);
    xrDestroyInstance(instance);
    say("destroyed, exiting");
    if (logf_) fclose(logf_);
    return 0;
}
