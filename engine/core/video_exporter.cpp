#include "core/video_exporter.hpp"
#include "core/wgpu_context.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace increation {

std::string VideoExporter::buildEncoderArgs(const std::string& encoderName) {
    std::string enc;
    enc.reserve(encoderName.size());
    for (char c : encoderName) {
        enc.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (enc == "nvenc" || enc == "h264_nvenc") {
        return "-c:v h264_nvenc -preset p5 -tune hq -rc vbr -cq 16 -b:v 0 -pix_fmt yuv420p";
    }
    if (enc == "amf" || enc == "h264_amf") {
        return "-c:v h264_amf -quality balanced -rc cqp -qp_i 16 -qp_p 16 -pix_fmt yuv420p";
    }
    if (enc == "qsv" || enc == "h264_qsv") {
        return "-c:v h264_qsv -preset medium -global_quality 16 -pix_fmt yuv420p";
    }
    if (enc == "videotoolbox" || enc == "h264_videotoolbox") {
        return "-c:v h264_videotoolbox -q:v 68 -pix_fmt yuv420p";
    }
    return "-c:v libx264 -preset veryfast -crf 15 -x264-params rc-lookahead=10 -pix_fmt yuv420p";
}

bool VideoExporter::run(WgpuContext& gpu,
                        const VideoExportConfig& config,
                        const RenderFrameFn& renderFrame,
                        const RenderAudioFn& renderAudio) {
    if (config.outputDir.empty() || config.durationSec <= 0.0 || !renderFrame) {
        return false;
    }

    std::filesystem::create_directories(config.outputDir);

    const uint32_t fps = std::clamp(config.fps, 15u, 120u);
    const float fixedDt = 1.0f / static_cast<float>(fps);
    const uint64_t totalFrames = static_cast<uint64_t>(std::ceil(config.durationSec * static_cast<double>(fps)));
    const uint32_t sampleRate = (config.sampleRate > 0) ? config.sampleRate : 48000u;
    const uint32_t samplesPerFrame = sampleRate / fps;

    const std::string logPath = config.outputDir + "/export.log";
    FILE* fLog = std::fopen(logPath.c_str(), "w");
    auto logMsg = [&](const std::string& msg) {
        std::fprintf(stderr, "%s\n", msg.c_str());
        std::fflush(stderr);
        if (fLog) {
            std::fprintf(fLog, "%s\n", msg.c_str());
            std::fflush(fLog);
        }
    };

    const std::string videoOnlyPath = config.outputDir + "/video_only.mp4";
    const std::string rawPath = config.outputDir + "/frames.raw";
    const std::string wavPath = config.outputDir + "/audio.wav";

    const bool isBgra = (gpu.colorFormat() == WGPUTextureFormat_BGRA8Unorm ||
                         gpu.colorFormat() == WGPUTextureFormat_BGRA8UnormSrgb);
    const char* pixFmt = isBgra ? "bgra" : "rgba";
    const std::string encArgs = buildEncoderArgs(config.videoEncoder);

    FILE* fPipe = nullptr;
    FILE* fRaw = nullptr;
    bool usingPipe = false;
#ifdef _WIN32
    HANDLE hFfmpegProc = nullptr;
#endif

    if (!config.ffmpegBin.empty()) {
        std::string ffCmd = "\"" + config.ffmpegBin + "\" -y -loglevel error "
                            "-f rawvideo -pix_fmt " + pixFmt + " -s " +
                            std::to_string(gpu.width()) + "x" + std::to_string(gpu.height()) +
                            " -r " + std::to_string(fps) +
                            " -i - " + encArgs + " \"" + videoOnlyPath + "\"";
#ifdef _WIN32
        HANDLE hRead = nullptr, hWrite = nullptr;
        SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        if (CreatePipe(&hRead, &hWrite, &sa, 8u * 1024u * 1024u)) {
            SetHandleInformation(hWrite, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdInput = hRead;
            si.hStdOutput = INVALID_HANDLE_VALUE;
            si.hStdError = INVALID_HANDLE_VALUE;
            PROCESS_INFORMATION pi{};
            std::vector<char> cmdBuf(ffCmd.begin(), ffCmd.end());
            cmdBuf.push_back('\0');
            if (CreateProcessA(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                               CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                CloseHandle(hRead);
                CloseHandle(pi.hThread);
                hFfmpegProc = pi.hProcess;
                int fd = _open_osfhandle(reinterpret_cast<intptr_t>(hWrite), _O_WRONLY | _O_BINARY);
                if (fd != -1) {
                    fPipe = _fdopen(fd, "wb");
                } else {
                    CloseHandle(hWrite);
                }
            } else {
                CloseHandle(hRead);
                CloseHandle(hWrite);
            }
        }
#else
        fPipe = popen(ffCmd.c_str(), "w");
#endif
        usingPipe = (fPipe != nullptr);
        if (usingPipe) {
            logMsg("[Increation Export] FFmpeg pipe connected (" +
                   std::to_string(gpu.width()) + "x" + std::to_string(gpu.height()) +
                   " @ " + std::to_string(fps) + "fps, encoder: " + config.videoEncoder + ")");
        } else {
            logMsg("[Increation Export] FFmpeg pipe failed; falling back to frames.raw.");
        }
    }

    if (!usingPipe) {
        fRaw = std::fopen(rawPath.c_str(), "wb");
    }
    FILE* fWav = std::fopen(wavPath.c_str(), "wb");
    if ((!fPipe && !fRaw) || !fWav) {
        logMsg("[Increation Export] Failed to open output files.");
        if (fLog) std::fclose(fLog);
        return false;
    }

    // Write placeholder 44-byte stereo 16-bit PCM WAV header
    const uint32_t byteRate = sampleRate * 4u;
    uint8_t wavHdr[44]{
        'R','I','F','F', 0,0,0,0, 'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0, 2,0,
        static_cast<uint8_t>(sampleRate & 0xFF),
        static_cast<uint8_t>((sampleRate >> 8) & 0xFF),
        static_cast<uint8_t>((sampleRate >> 16) & 0xFF),
        static_cast<uint8_t>((sampleRate >> 24) & 0xFF),
        static_cast<uint8_t>(byteRate & 0xFF),
        static_cast<uint8_t>((byteRate >> 8) & 0xFF),
        static_cast<uint8_t>((byteRate >> 16) & 0xFF),
        static_cast<uint8_t>((byteRate >> 24) & 0xFF),
        4,0, 16,0,
        'd','a','t','a', 0,0,0,0
    };
    std::fwrite(wavHdr, 1, 44, fWav);

    // 3-buffer async writer thread overlaps GPU rendering/readback with FFmpeg pipe encoding
    FILE* videoOutFile = usingPipe ? fPipe : fRaw;
    constexpr size_t kMaxQueuedFrames = 3;
    std::mutex pipeMutex;
    std::condition_variable pipeCv;
    std::deque<std::vector<uint8_t>> readyFrames;
    std::deque<std::vector<uint8_t>> freeFrames;
    bool writerDone = false;

    std::thread writerThread([&]() {
        while (true) {
            std::vector<uint8_t> buf;
            {
                std::unique_lock<std::mutex> lk(pipeMutex);
                pipeCv.wait(lk, [&]() { return !readyFrames.empty() || writerDone; });
                if (readyFrames.empty()) break;
                buf = std::move(readyFrames.front());
                readyFrames.pop_front();
                pipeCv.notify_one();
            }
            if (!buf.empty()) {
                std::fwrite(buf.data(), 1, buf.size(), videoOutFile);
            }
            {
                std::lock_guard<std::mutex> lk(pipeMutex);
                if (freeFrames.size() < kMaxQueuedFrames) {
                    freeFrames.push_back(std::move(buf));
                }
            }
        }
    });

    std::vector<int16_t> audioScratch(static_cast<size_t>(samplesPerFrame) * 2u, 0);
    uint32_t totalAudioBytes = 0;

    for (uint64_t frame = 0; frame < totalFrames; ++frame) {
        const double timeSec = static_cast<double>(frame) / static_cast<double>(fps);
        if (!renderFrame(frame, timeSec, fixedDt)) {
            logMsg("[Increation Export] Frame render aborted at frame " + std::to_string(frame));
            break;
        }

        std::vector<uint8_t> frameBytes;
        {
            std::unique_lock<std::mutex> lk(pipeMutex);
            pipeCv.wait(lk, [&]() { return readyFrames.size() < kMaxQueuedFrames; });
            if (!freeFrames.empty()) {
                frameBytes = std::move(freeFrames.front());
                freeFrames.pop_front();
            }
        }

        bool frameBgra = isBgra;
        if (!gpu.readbackOffscreen(frameBytes, frameBgra)) {
            logMsg("[Increation Export] Readback failed at frame " + std::to_string(frame));
            break;
        }

        {
            std::lock_guard<std::mutex> lk(pipeMutex);
            readyFrames.push_back(std::move(frameBytes));
        }
        pipeCv.notify_one();

        std::fill(audioScratch.begin(), audioScratch.end(), int16_t{0});
        if (renderAudio) {
            renderAudio(frame, audioScratch.data(), samplesPerFrame);
        }
        const uint32_t audioChunkBytes = samplesPerFrame * 4u;
        std::fwrite(audioScratch.data(), 1, audioChunkBytes, fWav);
        totalAudioBytes += audioChunkBytes;

        if ((frame + 1) % fps == 0 || frame + 1 == totalFrames) {
            const int pct = static_cast<int>((100.0 * static_cast<double>(frame + 1)) / static_cast<double>(totalFrames));
            logMsg("[Increation Export] " + std::to_string(frame + 1) + "/" +
                   std::to_string(totalFrames) + " frames (" + std::to_string(pct) + "%)");
        }
    }

    {
        std::lock_guard<std::mutex> lk(pipeMutex);
        writerDone = true;
    }
    pipeCv.notify_all();
    writerThread.join();

    // Patch WAV header sizes
    std::fseek(fWav, 4, SEEK_SET);
    uint32_t riffSize = 36u + totalAudioBytes;
    std::fwrite(&riffSize, 4, 1, fWav);
    std::fseek(fWav, 40, SEEK_SET);
    std::fwrite(&totalAudioBytes, 4, 1, fWav);
    std::fclose(fWav);

    if (usingPipe) {
        std::fclose(fPipe);
#ifdef _WIN32
        if (hFfmpegProc) {
            WaitForSingleObject(hFfmpegProc, INFINITE);
            CloseHandle(hFfmpegProc);
        }
#endif
    } else if (fRaw) {
        std::fclose(fRaw);
    }

    logMsg("[Increation Export] Complete.");
    if (fLog) std::fclose(fLog);
    return true;
}

} // namespace increation
