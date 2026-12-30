#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace increation {

struct ScheduledAudioClip {
    std::string path;
    double startSec = 0.0;
    float gain = 1.0f;
};

class OfflineAudioMixer {
public:
    explicit OfflineAudioMixer(uint32_t sampleRate = 48000);

    bool prepare(const std::vector<ScheduledAudioClip>& clips, double totalDurationSec);
    void renderFrame(uint64_t frameIndex, uint32_t samplesPerFrame, int16_t* outStereoInterleaved) const;

    uint32_t sampleRate() const { return sampleRate_; }

private:
    uint32_t sampleRate_ = 48000;
    std::vector<float> masterStereo_; // Interleaved L/R float buffer
};

} // namespace increation
