#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DEVICE_IO
#include "miniaudio.h"

#include "core/audio_mixer.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace increation {

OfflineAudioMixer::OfflineAudioMixer(uint32_t sampleRate)
    : sampleRate_(sampleRate > 0 ? sampleRate : 48000u) {}

bool OfflineAudioMixer::prepare(const std::vector<ScheduledAudioClip>& clips, double totalDurationSec) {
    const uint64_t totalFrames = static_cast<uint64_t>(std::ceil(std::max(0.1, totalDurationSec) * sampleRate_));
    masterStereo_.assign(static_cast<size_t>(totalFrames * 2u), 0.0f);

    for (const auto& clip : clips) {
        if (clip.path.empty()) continue;

        ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, sampleRate_);
        ma_decoder decoder{};
        if (ma_decoder_init_file(clip.path.c_str(), &cfg, &decoder) != MA_SUCCESS) {
            std::cerr << "[Increation Audio] Warning: could not decode clip: " << clip.path << "\n";
            continue;
        }

        const uint64_t startFrame = static_cast<uint64_t>(std::max(0.0, clip.startSec) * sampleRate_);
        std::vector<float> chunk(4096u * 2u);
        uint64_t writeFrame = startFrame;

        while (writeFrame < totalFrames) {
            ma_uint64 framesRead = 0;
            ma_result res = ma_decoder_read_pcm_frames(&decoder, chunk.data(), 4096u, &framesRead);
            if (framesRead == 0 || (res != MA_SUCCESS && res != MA_AT_END)) {
                break;
            }
            const uint64_t copyFrames = std::min<uint64_t>(framesRead, totalFrames - writeFrame);
            for (uint64_t i = 0; i < copyFrames * 2u; ++i) {
                masterStereo_[static_cast<size_t>(writeFrame * 2u + i)] += chunk[static_cast<size_t>(i)] * clip.gain;
            }
            writeFrame += copyFrames;
            if (res == MA_AT_END) break;
        }

        ma_decoder_uninit(&decoder);
    }

    return true;
}

void OfflineAudioMixer::renderFrame(uint64_t frameIndex, uint32_t samplesPerFrame, int16_t* outStereoInterleaved) const {
    if (!outStereoInterleaved || samplesPerFrame == 0) return;

    const uint64_t startSample = frameIndex * static_cast<uint64_t>(samplesPerFrame) * 2u;
    const uint64_t count = static_cast<uint64_t>(samplesPerFrame) * 2u;
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t idx = startSample + i;
        float v = (idx < masterStereo_.size()) ? masterStereo_[static_cast<size_t>(idx)] : 0.0f;
        v = std::clamp(v, -1.0f, 1.0f);
        outStereoInterleaved[i] = static_cast<int16_t>(std::lrint(v * 32767.0f));
    }
}

} // namespace increation
