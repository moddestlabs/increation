#pragma once

#include <webgpu/webgpu.h>
#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#endif

#include <cstdint>
#include <string>
#include <vector>

struct GLFWwindow;

namespace increation {

struct WgpuContextConfig {
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t msaaSamples = 4;
    bool headless = false;
    bool preferLowPowerGpu = false;
    std::string windowTitle = "EatsFilm";
};

class WgpuContext {
public:
    WgpuContext() = default;
    ~WgpuContext();

    WgpuContext(const WgpuContext&) = delete;
    WgpuContext& operator=(const WgpuContext&) = delete;

    bool initialize(const WgpuContextConfig& config);
    void shutdown();

    bool resize(uint32_t width, uint32_t height);
    bool shouldClose() const;
    void pollEvents() const;

    // Acquire target view for the current frame (either swapchain or offscreen resolve target).
    // Returns nullptr if surface is temporarily unavailable.
    WGPUTextureView beginFrame(WGPUTextureView* outMsaaView = nullptr);
    void endFrame(WGPUCommandBuffer cmd);

    // Readback the latest offscreen frame into tightly packed native pixel bytes (BGRA or RGBA).
    bool readbackOffscreen(std::vector<uint8_t>& outBytes, bool& outIsBgra);

    WGPUInstance instance() const { return instance_; }
    WGPUAdapter adapter() const { return adapter_; }
    WGPUDevice device() const { return device_; }
    WGPUQueue queue() const { return queue_; }
    WGPUTextureFormat colorFormat() const { return colorFormat_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    uint32_t msaaSamples() const { return msaaSamples_; }
    bool isHeadless() const { return headless_; }
    GLFWwindow* window() const { return window_; }

private:
    bool createSurfaceFromGlfw();
    bool createRenderTargets(uint32_t width, uint32_t height);
    void releaseRenderTargets();

    GLFWwindow* window_ = nullptr;
    WGPUInstance instance_ = nullptr;
    WGPUSurface surface_ = nullptr;
    WGPUAdapter adapter_ = nullptr;
    WGPUDevice device_ = nullptr;
    WGPUQueue queue_ = nullptr;

    WGPUTextureFormat colorFormat_ = WGPUTextureFormat_BGRA8Unorm;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t msaaSamples_ = 4;
    bool headless_ = false;

    // Live swapchain current frame
    WGPUSurfaceTexture currentSurfaceTex_{};
    WGPUTextureView currentSurfaceView_ = nullptr;

    // Offscreen / MSAA targets
    WGPUTexture msaaTex_ = nullptr;
    WGPUTextureView msaaView_ = nullptr;
    WGPUTexture offscreenTex_ = nullptr;
    WGPUTextureView offscreenView_ = nullptr;
    WGPUBuffer readbackBuf_ = nullptr;
    uint32_t readbackStride_ = 0;
};

} // namespace increation
