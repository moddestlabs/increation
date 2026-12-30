#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace increation {

class WgpuContext;

struct VideoExportConfig {
    std::string outputDir;
    std::string ffmpegBin;
    std::string videoEncoder = "auto";
    uint32_t width = 3840;
    uint32_t height = 2160;
    uint32_t fps = 60;
    uint32_t sampleRate = 48000;
    double durationSec = 5.0;
};

using RenderFrameFn = std::function<bool(uint64_t frameIndex, double timeSec, float dtSec)>;
using RenderAudioFn = std::function<void(uint64_t frameIndex, int16_t* stereoInterleaved, uint32_t sampleFrames)>;

class VideoExporter {
public:
    static std::string buildEncoderArgs(const std::string& encoderName);

    bool run(WgpuContext& gpu,
             const VideoExportConfig& config,
             const RenderFrameFn& renderFrame,
             const RenderAudioFn& renderAudio);
};

} // namespace increation
