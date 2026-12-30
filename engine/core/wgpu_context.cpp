#include "core/wgpu_context.hpp"

#include <GLFW/glfw3.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#elif defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>

namespace increation {

namespace {
uint32_t alignUp256(uint32_t v) {
    return (v + 255u) & ~255u;
}
} // namespace

WgpuContext::~WgpuContext() {
    shutdown();
}

bool WgpuContext::initialize(const WgpuContextConfig& config) {
    width_ = std::max(1u, config.width);
    height_ = std::max(1u, config.height);
    msaaSamples_ = (config.msaaSamples >= 4) ? 4u : 1u;
    headless_ = config.headless;

#ifdef __EMSCRIPTEN__
    headless_ = false;
    {
        double cssW = 0.0, cssH = 0.0;
        if (emscripten_get_element_css_size("#canvas", &cssW, &cssH) == EMSCRIPTEN_RESULT_SUCCESS &&
            cssW > 1.0 && cssH > 1.0) {
            const double dpr = std::clamp(emscripten_get_device_pixel_ratio(), 1.0, 2.0);
            width_ = std::max(1u, static_cast<uint32_t>(std::lround(cssW * dpr)));
            height_ = std::max(1u, static_cast<uint32_t>(std::lround(cssH * dpr)));
            emscripten_set_canvas_element_size("#canvas", static_cast<int>(width_), static_cast<int>(height_));
        }
    }

    if (!glfwInit()) {
        std::cerr << "[Increation] Failed to initialize GLFW (Emscripten).\n";
        return false;
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    window_ = glfwCreateWindow(static_cast<int>(width_), static_cast<int>(height_),
                               config.windowTitle.c_str(), nullptr, nullptr);
    if (!window_) {
        std::cerr << "[Increation] Failed to create GLFW window (Emscripten).\n";
        glfwTerminate();
        return false;
    }

    const int hasDevice = EM_ASM_INT({
        return (typeof Module !== 'undefined' && Module['preinitializedWebGPUDevice']) ? 1 : 0;
    });
    if (!hasDevice) {
        std::cerr << "[Increation] WebGPU device unavailable (Module.preinitializedWebGPUDevice not set).\n";
        return false;
    }

    device_ = emscripten_webgpu_get_device();
    if (!device_) {
        std::cerr << "[Increation] emscripten_webgpu_get_device() returned null.\n";
        return false;
    }
    queue_ = wgpuDeviceGetQueue(device_);

    WGPUInstanceDescriptor instDesc{};
    instance_ = wgpuCreateInstance(&instDesc);
    if (!instance_) {
        std::cerr << "[Increation] wgpuCreateInstance failed.\n";
        return false;
    }

    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvasDesc{};
    canvasDesc.chain.sType = WGPUSType_EmscriptenSurfaceSourceCanvasHTMLSelector;
    canvasDesc.selector = WGPUStringView{"#canvas", 7};

    WGPUSurfaceDescriptor surfDesc{};
    surfDesc.nextInChain = reinterpret_cast<WGPUChainedStruct*>(&canvasDesc);
    surface_ = wgpuInstanceCreateSurface(instance_, &surfDesc);
    if (!surface_) {
        std::cerr << "[Increation] Failed to create WebGPU canvas surface.\n";
        return false;
    }

    const int prefersRgba = EM_ASM_INT({
        if (typeof navigator !== 'undefined' && navigator.gpu && typeof navigator.gpu.getPreferredCanvasFormat === 'function') {
            return navigator.gpu.getPreferredCanvasFormat() === 'rgba8unorm' ? 1 : 0;
        }
        return 0;
    });
    colorFormat_ = prefersRgba ? WGPUTextureFormat_RGBA8Unorm : WGPUTextureFormat_BGRA8Unorm;
    std::cout << "[Increation] WebGPU Browser Context ready (" << width_ << "x" << height_
              << ", format=" << (prefersRgba ? "rgba8unorm" : "bgra8unorm") << ")\n";
    return createRenderTargets(width_, height_);
#else
    if (!headless_) {
        if (!glfwInit()) {
            std::cerr << "[Increation] Failed to initialize GLFW.\n";
            return false;
        }
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
        window_ = glfwCreateWindow(static_cast<int>(width_), static_cast<int>(height_),
                                   config.windowTitle.c_str(), nullptr, nullptr);
        if (!window_) {
            std::cerr << "[Increation] Failed to create GLFW window.\n";
            glfwTerminate();
            return false;
        }
    }

    WGPUInstanceDescriptor instDesc{};
    instance_ = wgpuCreateInstance(&instDesc);
    if (!instance_) {
        std::cerr << "[Increation] wgpuCreateInstance failed.\n";
        return false;
    }

    if (!headless_ && !createSurfaceFromGlfw()) {
        std::cerr << "[Increation] Failed to create WGPUSurface from GLFW window.\n";
        return false;
    }

    struct ReqData {
        WGPUAdapter adapter = nullptr;
        WGPUDevice device = nullptr;
    } req;

    WGPURequestAdapterOptions aOpt{};
    aOpt.compatibleSurface = surface_;
    aOpt.powerPreference = config.preferLowPowerGpu
        ? WGPUPowerPreference_LowPower
        : WGPUPowerPreference_HighPerformance;

    WGPURequestAdapterCallbackInfo aCb{};
    aCb.mode = WGPUCallbackMode_AllowProcessEvents;
    aCb.userdata1 = &req;
    aCb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adp, WGPUStringView, void* u, void*) {
        if (status == WGPURequestAdapterStatus_Success) {
            static_cast<ReqData*>(u)->adapter = adp;
        }
    };
    wgpuInstanceRequestAdapter(instance_, &aOpt, aCb);
    wgpuInstanceProcessEvents(instance_);
    adapter_ = req.adapter;
    if (!adapter_) {
        std::cerr << "[Increation] Failed to acquire WGPUAdapter.\n";
        return false;
    }

    {
        WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
        if (wgpuAdapterGetInfo(adapter_, &info) == WGPUStatus_Success) {
            std::string devName = (info.device.data && info.device.length > 0)
                ? std::string(info.device.data, info.device.length)
                : "Unknown GPU";
            std::cout << "[Increation] WebGPU Adapter: " << devName << "\n";
            wgpuAdapterInfoFreeMembers(info);
        }
    }

    WGPUDeviceDescriptor dDesc{};
    dDesc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dDesc.deviceLostCallbackInfo.callback = [](WGPUDevice const*, WGPUDeviceLostReason reason, WGPUStringView msg, void*, void*) {
        if (reason == WGPUDeviceLostReason_Destroyed) return;
        std::cerr << "[Increation] WebGPU Device lost (" << static_cast<int>(reason) << "): ";
        if (msg.data && msg.length > 0) {
            std::cerr.write(msg.data, static_cast<std::streamsize>(msg.length));
        }
        std::cerr << "\n";
    };
    dDesc.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const*, WGPUErrorType type, WGPUStringView msg, void*, void*) {
        std::cerr << "[Increation] WebGPU Error (" << static_cast<int>(type) << "): ";
        if (msg.data && msg.length > 0) {
            std::cerr.write(msg.data, static_cast<std::streamsize>(msg.length));
        }
        std::cerr << "\n";
    };

    WGPURequestDeviceCallbackInfo dCb{};
    dCb.mode = WGPUCallbackMode_AllowProcessEvents;
    dCb.userdata1 = &req;
    dCb.callback = [](WGPURequestDeviceStatus status, WGPUDevice dev, WGPUStringView, void* u, void*) {
        if (status == WGPURequestDeviceStatus_Success) {
            static_cast<ReqData*>(u)->device = dev;
        }
    };
    wgpuAdapterRequestDevice(adapter_, &dDesc, dCb);
    wgpuInstanceProcessEvents(instance_);
    device_ = req.device;
    if (!device_) {
        std::cerr << "[Increation] Failed to acquire WGPUDevice.\n";
        return false;
    }

    queue_ = wgpuDeviceGetQueue(device_);
    colorFormat_ = WGPUTextureFormat_BGRA8Unorm;

    if (surface_) {
        WGPUSurfaceCapabilities caps{};
        wgpuSurfaceGetCapabilities(surface_, adapter_, &caps);
        for (size_t i = 0; i < caps.formatCount; ++i) {
            if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm ||
                caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
                colorFormat_ = caps.formats[i];
                break;
            }
        }
        wgpuSurfaceCapabilitiesFreeMembers(caps);
    }

    return createRenderTargets(width_, height_);
#endif
}

bool WgpuContext::createSurfaceFromGlfw() {
#ifdef _WIN32
    HWND hwnd = glfwGetWin32Window(window_);
    if (!hwnd) return false;
    WGPUSurfaceSourceWindowsHWND winSource{};
    winSource.chain.sType = WGPUSType_SurfaceSourceWindowsHWND;
    winSource.hinstance = GetModuleHandle(nullptr);
    winSource.hwnd = hwnd;
    WGPUSurfaceDescriptor surfDesc{};
    surfDesc.nextInChain = &winSource.chain;
    surface_ = wgpuInstanceCreateSurface(instance_, &surfDesc);
    return surface_ != nullptr;
#else
    return false;
#endif
}

bool WgpuContext::createRenderTargets(uint32_t width, uint32_t height) {
    releaseRenderTargets();
    width_ = std::max(1u, width);
    height_ = std::max(1u, height);

    if (surface_) {
        WGPUSurfaceConfiguration sCfg{};
        sCfg.device = device_;
        sCfg.format = colorFormat_;
        sCfg.usage = WGPUTextureUsage_RenderAttachment;
        sCfg.alphaMode = WGPUCompositeAlphaMode_Opaque;
        sCfg.width = width_;
        sCfg.height = height_;
        sCfg.presentMode = WGPUPresentMode_Fifo;
        wgpuSurfaceConfigure(surface_, &sCfg);
    }

    if (msaaSamples_ > 1) {
        WGPUTextureDescriptor msaaDesc{};
        msaaDesc.usage = WGPUTextureUsage_RenderAttachment;
        msaaDesc.dimension = WGPUTextureDimension_2D;
        msaaDesc.size = {width_, height_, 1};
        msaaDesc.format = colorFormat_;
        msaaDesc.mipLevelCount = 1;
        msaaDesc.sampleCount = msaaSamples_;
        msaaTex_ = wgpuDeviceCreateTexture(device_, &msaaDesc);
        if (!msaaTex_) return false;
        msaaView_ = wgpuTextureCreateView(msaaTex_, nullptr);
    }

    if (headless_) {
        WGPUTextureDescriptor offDesc{};
        offDesc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
        offDesc.dimension = WGPUTextureDimension_2D;
        offDesc.size = {width_, height_, 1};
        offDesc.format = colorFormat_;
        offDesc.mipLevelCount = 1;
        offDesc.sampleCount = 1;
        offscreenTex_ = wgpuDeviceCreateTexture(device_, &offDesc);
        if (!offscreenTex_) return false;
        offscreenView_ = wgpuTextureCreateView(offscreenTex_, nullptr);

        readbackStride_ = alignUp256(width_ * 4u);
        WGPUBufferDescriptor bufDesc{};
        bufDesc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
        bufDesc.size = static_cast<uint64_t>(readbackStride_) * static_cast<uint64_t>(height_);
        readbackBuf_ = wgpuDeviceCreateBuffer(device_, &bufDesc);
        if (!readbackBuf_) return false;
    }

    return true;
}

void WgpuContext::releaseRenderTargets() {
    if (readbackBuf_) { wgpuBufferRelease(readbackBuf_); readbackBuf_ = nullptr; }
    if (offscreenView_) { wgpuTextureViewRelease(offscreenView_); offscreenView_ = nullptr; }
    if (offscreenTex_) { wgpuTextureRelease(offscreenTex_); offscreenTex_ = nullptr; }
    if (msaaView_) { wgpuTextureViewRelease(msaaView_); msaaView_ = nullptr; }
    if (msaaTex_) { wgpuTextureRelease(msaaTex_); msaaTex_ = nullptr; }
}

bool WgpuContext::resize(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return false;
    if (width == width_ && height == height_) return true;
    return createRenderTargets(width, height);
}

bool WgpuContext::shouldClose() const {
    return window_ ? (glfwWindowShouldClose(window_) != 0) : false;
}

void WgpuContext::pollEvents() const {
    if (window_) {
        glfwPollEvents();
    }
}

WGPUTextureView WgpuContext::beginFrame(WGPUTextureView* outMsaaView) {
#ifdef __EMSCRIPTEN__
    {
        double cssW = 0.0, cssH = 0.0;
        if (emscripten_get_element_css_size("#canvas", &cssW, &cssH) == EMSCRIPTEN_RESULT_SUCCESS &&
            cssW > 1.0 && cssH > 1.0) {
            const double dpr = std::clamp(emscripten_get_device_pixel_ratio(), 1.0, 2.0);
            const uint32_t pixW = std::max(1u, static_cast<uint32_t>(std::lround(cssW * dpr)));
            const uint32_t pixH = std::max(1u, static_cast<uint32_t>(std::lround(cssH * dpr)));
            if (pixW != width_ || pixH != height_) {
                emscripten_set_canvas_element_size("#canvas", static_cast<int>(pixW), static_cast<int>(pixH));
                resize(pixW, pixH);
            }
        }
    }
#endif

    if (outMsaaView) {
        *outMsaaView = msaaView_;
    }

    if (headless_) {
        return offscreenView_;
    }

    if (!surface_) return nullptr;
    currentSurfaceTex_ = {};
    wgpuSurfaceGetCurrentTexture(surface_, &currentSurfaceTex_);
    if (currentSurfaceTex_.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
        currentSurfaceTex_.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (currentSurfaceTex_.texture) {
            wgpuTextureRelease(currentSurfaceTex_.texture);
            currentSurfaceTex_.texture = nullptr;
        }
        return nullptr;
    }

    currentSurfaceView_ = wgpuTextureCreateView(currentSurfaceTex_.texture, nullptr);
    return currentSurfaceView_;
}

void WgpuContext::endFrame(WGPUCommandBuffer cmd) {
    if (cmd) {
        wgpuQueueSubmit(queue_, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
    }

    if (!headless_ && surface_) {
#ifndef __EMSCRIPTEN__
        wgpuSurfacePresent(surface_);
#endif
        if (currentSurfaceView_) {
            wgpuTextureViewRelease(currentSurfaceView_);
            currentSurfaceView_ = nullptr;
        }
        if (currentSurfaceTex_.texture) {
            wgpuTextureRelease(currentSurfaceTex_.texture);
            currentSurfaceTex_.texture = nullptr;
        }
#ifdef __EMSCRIPTEN__
        if (instance_) {
            wgpuInstanceProcessEvents(instance_);
        }
#endif
    }
}

bool WgpuContext::readbackOffscreen(std::vector<uint8_t>& outBytes, bool& outIsBgra) {
#ifdef __EMSCRIPTEN__
    (void)outBytes;
    (void)outIsBgra;
    return false;
#else
    if (!headless_ || !offscreenTex_ || !readbackBuf_) return false;

    WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
    WGPUTexelCopyTextureInfo src{};
    src.texture = offscreenTex_;
    src.mipLevel = 0;
    src.origin = {0, 0, 0};
    src.aspect = WGPUTextureAspect_All;

    WGPUTexelCopyBufferInfo dst{};
    dst.buffer = readbackBuf_;
    dst.layout.offset = 0;
    dst.layout.bytesPerRow = readbackStride_;
    dst.layout.rowsPerImage = height_;

    WGPUExtent3D copySize{width_, height_, 1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder, &src, &dst, &copySize);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuCommandEncoderRelease(encoder);
    if (!cmd) return false;

    wgpuQueueSubmit(queue_, 1, &cmd);
    wgpuCommandBufferRelease(cmd);

    struct MapState {
        bool done = false;
        WGPUMapAsyncStatus status{};
    } mapState;

    WGPUBufferMapCallbackInfo cbInfo = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cbInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    cbInfo.userdata1 = &mapState;
    cbInfo.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void* u1, void*) {
        auto* st = static_cast<MapState*>(u1);
        if (st) {
            st->status = status;
            st->done = true;
        }
    };

    const size_t totalBytes = static_cast<size_t>(readbackStride_) * static_cast<size_t>(height_);
    wgpuBufferMapAsync(readbackBuf_, WGPUMapMode_Read, 0, totalBytes, cbInfo);
    while (!mapState.done) {
        wgpuDevicePoll(device_, true, nullptr);
    }
    if (mapState.status != WGPUMapAsyncStatus_Success) {
        return false;
    }

    const uint8_t* mapped = static_cast<const uint8_t*>(
        wgpuBufferGetConstMappedRange(readbackBuf_, 0, totalBytes));
    if (!mapped) {
        wgpuBufferUnmap(readbackBuf_);
        return false;
    }

    const size_t rowBytes = static_cast<size_t>(width_) * 4u;
    outBytes.resize(rowBytes * static_cast<size_t>(height_));
    for (uint32_t y = 0; y < height_; ++y) {
        std::memcpy(outBytes.data() + static_cast<size_t>(y) * rowBytes,
                    mapped + static_cast<size_t>(y) * readbackStride_,
                    rowBytes);
    }
    wgpuBufferUnmap(readbackBuf_);

    outIsBgra = (colorFormat_ == WGPUTextureFormat_BGRA8Unorm ||
                 colorFormat_ == WGPUTextureFormat_BGRA8UnormSrgb);
    return true;
#endif
}

void WgpuContext::shutdown() {
    releaseRenderTargets();
    if (queue_) { wgpuQueueRelease(queue_); queue_ = nullptr; }
    if (device_) { wgpuDeviceRelease(device_); device_ = nullptr; }
    if (adapter_) { wgpuAdapterRelease(adapter_); adapter_ = nullptr; }
    if (surface_) { wgpuSurfaceRelease(surface_); surface_ = nullptr; }
    if (instance_) { wgpuInstanceRelease(instance_); instance_ = nullptr; }
    if (window_) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
        glfwTerminate();
    }
}

} // namespace increation
