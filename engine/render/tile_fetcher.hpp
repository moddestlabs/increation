#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace increation {

struct TileKey {
    int z = 0;
    int x = 0;
    int y = 0;

    bool operator==(const TileKey& o) const noexcept {
        return z == o.z && x == o.x && y == o.y;
    }
};

struct TileKeyHash {
    size_t operator()(const TileKey& k) const noexcept {
        const uint64_t v = (static_cast<uint64_t>(k.z & 0x3F) << 44) |
                           (static_cast<uint64_t>(k.x & 0x3FFFFF) << 22) |
                           static_cast<uint64_t>(k.y & 0x3FFFFF);
        return std::hash<uint64_t>{}(v);
    }
};

struct DecodedTile {
    TileKey key{};
    uint32_t width = 256;
    uint32_t height = 256;
    std::vector<float> heightsM;       // 256x256 float32 meters (true bathymetry + land elevation)
    std::vector<uint8_t> waterMask;    // 256x256 R8 (0 = land, 128 = ancient inland lake, 255 = ocean/sea)
    bool valid = false;
};

/**
 * Asynchronous background tile fetcher with persistent local disk cache.
 * Downloads AWS Terrarium DEM tiles via native WinHTTP (or Emscripten fetch),
 * decodes true elevation & historical water/basin masks on worker threads, and
 * delivers ready-to-upload DecodedTile payloads to the render thread.
 */
class TileFetcher {
public:
    TileFetcher() = default;
    ~TileFetcher();

    TileFetcher(const TileFetcher&) = delete;
    TileFetcher& operator=(const TileFetcher&) = delete;

    void start(const std::string& cacheDir, int workerCount = 4);
    void stop();

    // Enqueue a tile request (deduplicated; highPriority pushes to front of queue)
    void requestTile(TileKey key, bool highPriority = false);

    // Drop queued (not yet active) requests from stale zoom levels when zooming rapidly
    void pruneStaleZoom(int keepZoom, int minPinnedZoom = 2);

    // Pop up to maxCount decoded tiles ready for GPU upload
    void popCompleted(std::vector<DecodedTile>& outTiles, size_t maxCount = 4);

    size_t pendingCount() const;

#ifdef __EMSCRIPTEN__
    struct WebState;
#endif

private:
    void workerLoop();
    DecodedTile fetchAndDecode(TileKey key);
    bool loadOrDownload(const std::wstring& host,
                        const std::wstring& urlPath,
                        const std::string& cachePath,
                        std::vector<uint8_t>& outBytes,
                        const std::wstring& referer = L"");

    std::string cacheDir_;
    std::atomic<bool> running_{false};
    std::vector<std::thread> workers_;

    mutable std::mutex reqMutex_;
    std::condition_variable reqCv_;
    std::deque<TileKey> reqQueue_;
    std::unordered_set<TileKey, TileKeyHash> inFlight_;

    std::mutex doneMutex_;
    std::deque<DecodedTile> doneQueue_;

#ifdef __EMSCRIPTEN__
    std::shared_ptr<WebState> webState_;
    void pumpWebQueue();
#endif
};

} // namespace increation
