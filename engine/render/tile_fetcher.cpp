#include "render/tile_fetcher.hpp"

#include <stb_image.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/fetch.h>
#elif defined(_WIN32)
#include <windows.h>
#include <winhttp.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace increation {

namespace {

namespace fs = std::filesystem;

constexpr double kPi = 3.14159265358979323846;

bool isSubSeaDryDepression(double lat, double lon) noexcept {
    // Jordan Rift Valley (contains Galilee & Dead Sea handled separately as ancient lakes)
    if (lat >= 29.55 && lat <= 33.35 && lon >= 35.10 && lon <= 35.85) return true;
    // Caspian / Aral Depression (Caspian Sea itself is handled separately as an ancient lake)
    if (lat >= 36.20 && lat <= 49.50 && lon >= 46.00 && lon <= 56.50) return true;
    // Qattara Depression, Egypt
    if (lat >= 28.50 && lat <= 30.60 && lon >= 26.20 && lon <= 29.40) return true;
    // Afar / Danakil Depression
    if (lat >= 11.00 && lat <= 15.20 && lon >= 39.80 && lon <= 42.60) return true;
    // Turpan Depression
    if (lat >= 42.30 && lat <= 43.20 && lon >= 88.50 && lon <= 90.20) return true;
    // Death Valley / Salton Trough
    if (lat >= 32.50 && lat <= 37.00 && lon >= -117.60 && lon <= -115.20) return true;
    // Lake Eyre Basin
    if (lat >= -29.80 && lat <= -27.50 && lon >= 136.50 && lon <= 138.50) return true;
    return false;
}

bool isAncientInlandLake(double lat, double lon, float elev, float slope) noexcept {
    if (slope > 3.2f) return false;
    // Sea of Galilee (~ -209m)
    if (lat >= 32.69 && lat <= 32.90 && lon >= 35.52 && lon <= 35.67 && elev >= -225.0f && elev <= -195.0f) return true;
    // Dead Sea (~ -415m .. -430m)
    if (lat >= 30.92 && lat <= 31.81 && lon >= 35.33 && lon <= 35.60 && elev >= -445.0f && elev <= -375.0f) return true;
    // Caspian Sea (~ -28m, deep basin down to -1025m)
    if (lat >= 36.55 && lat <= 47.20 && lon >= 46.60 && lon <= 54.40 && elev <= -22.0f) return true;
    // Lake Van (~ 1648m)
    if (lat >= 38.25 && lat <= 39.00 && lon >= 42.15 && lon <= 43.35 && elev >= 1635.0f && elev <= 1662.0f) return true;
    // Lake Urmia (~ 1274m)
    if (lat >= 37.05 && lat <= 38.30 && lon >= 44.95 && lon <= 45.95 && elev >= 1260.0f && elev <= 1290.0f) return true;
    // Lake Tuz (~ 905m)
    if (lat >= 38.45 && lat <= 39.15 && lon >= 33.05 && lon <= 33.80 && elev >= 898.0f && elev <= 916.0f) return true;
    // Lake Victoria (~ 1134m)
    if (lat >= -3.10 && lat <= 0.55 && lon >= 31.50 && lon <= 34.90 && elev >= 1125.0f && elev <= 1145.0f) return true;
    // Lake Tanganyika (~ 773m)
    if (lat >= -8.90 && lat <= -3.30 && lon >= 29.00 && lon <= 31.30 && elev >= 760.0f && elev <= 785.0f) return true;
    // Lake Malawi (~ 474m)
    if (lat >= -14.50 && lat <= -9.40 && lon >= 33.80 && lon <= 35.40 && elev >= 465.0f && elev <= 485.0f) return true;
    // Lake Baikal (~ 456m)
    if (lat >= 51.40 && lat <= 55.90 && lon >= 103.60 && lon <= 109.90 && elev >= 448.0f && elev <= 465.0f) return true;
    // Lake Titicaca (~ 3812m)
    if (lat >= -16.60 && lat <= -15.20 && lon >= -70.10 && lon <= -68.60 && elev >= 3800.0f && elev <= 3825.0f) return true;
    // North American Great Lakes (Superior ~183m, Michigan/Huron ~176m, Erie ~174m, Ontario ~75m)
    if (lat >= 41.30 && lat <= 49.00 && lon >= -92.20 && lon <= -76.00) {
        if ((elev >= 170.0f && elev <= 190.0f) || (elev >= 70.0f && elev <= 82.0f)) return true;
    }
    return false;
}

DecodedTile decodeTilePayloads(TileKey key,
                               const std::vector<uint8_t>& demBytes) {
    DecodedTile out;
    out.key = key;
    if (demBytes.empty()) return out;

    int dw = 0, dh = 0, dch = 0;
    stbi_uc* demRgb = stbi_load_from_memory(demBytes.data(), static_cast<int>(demBytes.size()), &dw, &dh, &dch, 3);
    if (!demRgb || dw != 256 || dh != 256) {
        if (demRgb) stbi_image_free(demRgb);
        return out;
    }

    constexpr uint32_t kDim = 256;
    constexpr size_t kPixels = kDim * kDim;
    out.width = kDim;
    out.height = kDim;
    out.heightsM.resize(kPixels);
    out.waterMask.resize(kPixels, 0);

    // Decode AWS Terrarium RGB -> true float32 meters (preserving underwater bathymetry!)
    for (size_t i = 0; i < kPixels; ++i) {
        const float r = static_cast<float>(demRgb[i * 3u + 0u]);
        const float g = static_cast<float>(demRgb[i * 3u + 1u]);
        const float b = static_cast<float>(demRgb[i * 3u + 2u]);
        out.heightsM[i] = (r * 256.0f + g + b / 256.0f) - 32768.0f;
    }
    stbi_image_free(demRgb);

    // At high zoom (z >= 9), apply a gentle slope-gated smoothing pass on very flat plains
    // to suppress subtle SRTM radar noise and modern agricultural embankments/canals while
    // keeping hills, ridges, and valleys completely crisp.
    if (key.z >= 9) {
        std::vector<float> smoothed = out.heightsM;
        for (uint32_t y = 1; y + 1 < kDim; ++y) {
            for (uint32_t x = 1; x + 1 < kDim; ++x) {
                const size_t i = static_cast<size_t>(y) * kDim + x;
                const float c = out.heightsM[i];
                if (c <= 4.0f) continue;
                const float hL = out.heightsM[i - 1];
                const float hR = out.heightsM[i + 1];
                const float hU = out.heightsM[i - kDim];
                const float hD = out.heightsM[i + kDim];
                const float slope = std::hypot(hR - hL, hD - hU) * 0.5f;
                if (slope < 2.2f) {
                    const uint32_t edgeDist = std::min(std::min(x, kDim - 1u - x), std::min(y, kDim - 1u - y));
                    const float edgeTaper = std::clamp(static_cast<float>(edgeDist) / 4.0f, 0.0f, 1.0f);
                    const float avg = (hL + hR + hU + hD) * 0.25f;
                    const float blend = (1.0f - slope / 2.2f) * 0.55f * edgeTaper;
                    smoothed[i] = c + (avg - c) * blend;
                }
            }
        }
        out.heightsM.swap(smoothed);
    }

    // Geographic bounds of this Web Mercator tile for accurate basin classification
    const double nTiles = static_cast<double>(1 << key.z);
    const double invN = 1.0 / nTiles;
    const double lonMin = (static_cast<double>(key.x) * invN) * 360.0 - 180.0;
    const double lonSpan = invN * 360.0;

    // DEM-only historical water mask:
    //   0   = land (can still flood dynamically in shader when sea_level_m > elev_m)
    //   128 = natural ancient inland lake (e.g. Galilee, Dead Sea, Caspian, Van; excludes modern dams!)
    //   255 = ocean / sea
    std::vector<uint8_t> cls(kPixels, 0u);
    for (uint32_t y = 0; y < kDim; ++y) {
        const double tyFrac = (static_cast<double>(key.y) + (static_cast<double>(y) + 0.5) / static_cast<double>(kDim)) * invN;
        const double lat = std::atan(std::sinh(kPi * (1.0 - 2.0 * tyFrac))) * (180.0 / kPi);
        for (uint32_t x = 0; x < kDim; ++x) {
            const double lon = lonMin + ((static_cast<double>(x) + 0.5) / static_cast<double>(kDim)) * lonSpan;
            const size_t i = static_cast<size_t>(y) * kDim + x;
            const float elev = out.heightsM[i];
            const float hL = out.heightsM[static_cast<size_t>(y) * kDim + (x > 0 ? x - 1 : x)];
            const float hR = out.heightsM[static_cast<size_t>(y) * kDim + (x + 1 < kDim ? x + 1 : x)];
            const float hU = out.heightsM[static_cast<size_t>(y > 0 ? y - 1 : y) * kDim + x];
            const float hD = out.heightsM[static_cast<size_t>(y + 1 < kDim ? y + 1 : y) * kDim + x];
            const float slope = std::hypot(hR - hL, hD - hU) * 0.5f;

            if (isAncientInlandLake(lat, lon, elev, slope)) {
                cls[i] = 128u;
            } else if (elev <= -450.0f) {
                cls[i] = 255u;
            } else if (!isSubSeaDryDepression(lat, lon) && elev <= 0.05f && (elev <= -1.2f || slope < 3.5f)) {
                cls[i] = 255u;
            }
        }
    }

    // 1-pass 3x3 despeckle on ocean edges to remove isolated 1-pixel DEM coastal artifacts
    out.waterMask = cls;
    for (uint32_t y = 1; y + 1 < kDim; ++y) {
        for (uint32_t x = 1; x + 1 < kDim; ++x) {
            const size_t i = static_cast<size_t>(y) * kDim + x;
            if (cls[i] == 128u) continue;
            int oceanNeighbors = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    if (cls[static_cast<size_t>(static_cast<int>(y) + dy) * kDim +
                            static_cast<size_t>(static_cast<int>(x) + dx)] == 255u) {
                        ++oceanNeighbors;
                    }
                }
            }
            if (cls[i] == 0u && out.heightsM[i] <= 1.0f && oceanNeighbors >= 5) {
                out.waterMask[i] = 255u;
            } else if (cls[i] == 255u && out.heightsM[i] > -8.0f && oceanNeighbors <= 2) {
                out.waterMask[i] = 0u;
            }
        }
    }

    out.valid = true;
    return out;
}

#ifndef __EMSCRIPTEN__
bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

void writeFileBytesAtomic(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    fs::path p(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    const std::string tmpPath = path + ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary);
        if (!ofs.is_open()) return;
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    fs::rename(tmpPath, path, ec);
    if (ec) {
        fs::remove(tmpPath, ec);
    }
}

#ifdef _WIN32
bool httpsGetBytes(const std::wstring& host,
                   const std::wstring& path,
                   const std::wstring& referer,
                   std::vector<uint8_t>& out) {
    out.clear();
    HINTERNET hSession = WinHttpOpen(L"Increation/0.2 (CC-BY-4.0)",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    WinHttpSetTimeouts(hSession, 8000, 10000, 10000, 15000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(),
                                            nullptr,
                                            referer.empty() ? WINHTTP_NO_REFERER : referer.c_str(),
                                            WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (statusCode == 200) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                const size_t curSize = out.size();
                out.resize(curSize + avail);
                DWORD readBytes = 0;
                if (!WinHttpReadData(hRequest, out.data() + curSize, avail, &readBytes)) {
                    out.clear();
                    break;
                }
                out.resize(curSize + readBytes);
            }
            ok = !out.empty();
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}
#endif
#endif // !__EMSCRIPTEN__

} // namespace

#ifdef __EMSCRIPTEN__

struct TileFetcher::WebState {
    bool alive = true;
    TileFetcher* owner = nullptr;
    size_t activeTiles = 0;
};

namespace {

struct PendingWebTile {
    std::shared_ptr<TileFetcher::WebState> state;
    TileKey key{};
};

struct WebFetchCtx {
    std::shared_ptr<PendingWebTile> tile;
};

} // namespace

#endif

TileFetcher::~TileFetcher() {
    stop();
}

#ifdef __EMSCRIPTEN__

void TileFetcher::start(const std::string& cacheDir, int) {
    stop();
    cacheDir_ = cacheDir;
    webState_ = std::make_shared<WebState>();
    webState_->alive = true;
    webState_->owner = this;
    webState_->activeTiles = 0;
    running_.store(true);
}

void TileFetcher::stop() {
    if (!running_.exchange(false)) return;
    if (webState_) {
        webState_->alive = false;
        webState_->owner = nullptr;
        webState_.reset();
    }
    reqQueue_.clear();
    inFlight_.clear();
    doneQueue_.clear();
}

void TileFetcher::requestTile(TileKey key, bool highPriority) {
    if (!running_.load() || !webState_) return;
    if (inFlight_.find(key) != inFlight_.end()) return;
    if (reqQueue_.size() > 160) {
        TileKey dropped = reqQueue_.back();
        reqQueue_.pop_back();
        inFlight_.erase(dropped);
    }
    inFlight_.insert(key);
    if (highPriority) reqQueue_.push_front(key);
    else reqQueue_.push_back(key);
    pumpWebQueue();
}

void TileFetcher::pruneStaleZoom(int keepZoom, int minPinnedZoom) {
    if (!running_.load() || !webState_) return;
    std::deque<TileKey> kept;
    for (const auto& k : reqQueue_) {
        if (k.z == keepZoom || k.z <= minPinnedZoom) {
            kept.push_back(k);
        } else {
            inFlight_.erase(k);
        }
    }
    reqQueue_.swap(kept);
}

void TileFetcher::popCompleted(std::vector<DecodedTile>& outTiles, size_t maxCount) {
    while (!doneQueue_.empty() && outTiles.size() < maxCount) {
        outTiles.push_back(std::move(doneQueue_.front()));
        doneQueue_.pop_front();
    }
    pumpWebQueue();
}

size_t TileFetcher::pendingCount() const {
    return inFlight_.size();
}

void TileFetcher::pumpWebQueue() {
    if (!running_.load() || !webState_ || !webState_->alive) return;

    constexpr size_t kMaxConcurrentTiles = 6;
    while (webState_->activeTiles < kMaxConcurrentTiles && !reqQueue_.empty()) {
        const TileKey key = reqQueue_.front();
        reqQueue_.pop_front();
        ++webState_->activeTiles;

        auto pending = std::make_shared<PendingWebTile>();
        pending->state = webState_;
        pending->key = key;

        const std::string zStr = std::to_string(key.z);
        const std::string xStr = std::to_string(key.x);
        const std::string yStr = std::to_string(key.y);

        const std::string demUrl = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/" +
                                   zStr + "/" + xStr + "/" + yStr + ".png";

        emscripten_fetch_attr_t attr;
        emscripten_fetch_attr_init(&attr);
        std::strcpy(attr.requestMethod, "GET");
        attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
        attr.userData = new WebFetchCtx{pending};
        attr.onsuccess = [](emscripten_fetch_t* f) {
            auto* ctx = static_cast<WebFetchCtx*>(f->userData);
            auto pendingTile = ctx ? ctx->tile : nullptr;
            delete ctx;

            if (pendingTile && pendingTile->state && pendingTile->state->alive) {
                TileFetcher* owner = pendingTile->state->owner;
                if (pendingTile->state->activeTiles > 0) --pendingTile->state->activeTiles;
                if (owner) {
                    owner->inFlight_.erase(pendingTile->key);
                    if (f->data && f->numBytes > 0) {
                        std::vector<uint8_t> demBytes(
                            reinterpret_cast<const uint8_t*>(f->data),
                            reinterpret_cast<const uint8_t*>(f->data) + f->numBytes);
                        DecodedTile decoded = decodeTilePayloads(pendingTile->key, demBytes);
                        if (decoded.valid) {
                            owner->doneQueue_.push_back(std::move(decoded));
                        }
                    }
                    owner->pumpWebQueue();
                }
            }
            emscripten_fetch_close(f);
        };
        attr.onerror = [](emscripten_fetch_t* f) {
            auto* ctx = static_cast<WebFetchCtx*>(f->userData);
            auto pendingTile = ctx ? ctx->tile : nullptr;
            delete ctx;

            if (pendingTile && pendingTile->state && pendingTile->state->alive) {
                TileFetcher* owner = pendingTile->state->owner;
                if (pendingTile->state->activeTiles > 0) --pendingTile->state->activeTiles;
                if (owner) {
                    owner->inFlight_.erase(pendingTile->key);
                    owner->pumpWebQueue();
                }
            }
            emscripten_fetch_close(f);
        };
        emscripten_fetch(&attr, demUrl.c_str());
    }
}

void TileFetcher::workerLoop() {}
DecodedTile TileFetcher::fetchAndDecode(TileKey key) { return DecodedTile{key}; }
bool TileFetcher::loadOrDownload(const std::wstring&, const std::wstring&, const std::string&, std::vector<uint8_t>&, const std::wstring&) { return false; }

#else

void TileFetcher::start(const std::string& cacheDir, int workerCount) {
    stop();
    cacheDir_ = cacheDir;
    std::error_code ec;
    fs::create_directories(cacheDir_, ec);

    running_.store(true);
    const int n = std::clamp(workerCount, 1, 8);
    workers_.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        workers_.emplace_back(&TileFetcher::workerLoop, this);
    }
}

void TileFetcher::stop() {
    if (!running_.exchange(false)) return;
    reqCv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
    {
        std::lock_guard<std::mutex> lk(reqMutex_);
        reqQueue_.clear();
        inFlight_.clear();
    }
    {
        std::lock_guard<std::mutex> lk(doneMutex_);
        doneQueue_.clear();
    }
}

void TileFetcher::requestTile(TileKey key, bool highPriority) {
    if (!running_.load()) return;
    std::lock_guard<std::mutex> lk(reqMutex_);
    if (inFlight_.find(key) != inFlight_.end()) return;
    // Cap queue depth so rapid zooming prioritizes latest requests
    if (reqQueue_.size() > 160) {
        TileKey dropped = reqQueue_.back();
        reqQueue_.pop_back();
        inFlight_.erase(dropped);
    }
    inFlight_.insert(key);
    if (highPriority) reqQueue_.push_front(key);
    else reqQueue_.push_back(key);
    reqCv_.notify_one();
}

void TileFetcher::pruneStaleZoom(int keepZoom, int minPinnedZoom) {
    if (!running_.load()) return;
    std::lock_guard<std::mutex> lk(reqMutex_);
    std::deque<TileKey> kept;
    for (const auto& k : reqQueue_) {
        if (k.z == keepZoom || k.z <= minPinnedZoom) {
            kept.push_back(k);
        } else {
            inFlight_.erase(k);
        }
    }
    reqQueue_.swap(kept);
}

void TileFetcher::popCompleted(std::vector<DecodedTile>& outTiles, size_t maxCount) {
    std::lock_guard<std::mutex> lk(doneMutex_);
    while (!doneQueue_.empty() && outTiles.size() < maxCount) {
        outTiles.push_back(std::move(doneQueue_.front()));
        doneQueue_.pop_front();
    }
}

size_t TileFetcher::pendingCount() const {
    std::lock_guard<std::mutex> lk(reqMutex_);
    return inFlight_.size();
}

void TileFetcher::workerLoop() {
    while (running_.load()) {
        TileKey key{};
        {
            std::unique_lock<std::mutex> lk(reqMutex_);
            reqCv_.wait(lk, [&]() { return !running_.load() || !reqQueue_.empty(); });
            if (!running_.load()) break;
            key = reqQueue_.front();
            reqQueue_.pop_front();
        }

        DecodedTile tile = fetchAndDecode(key);

        {
            std::lock_guard<std::mutex> lk(reqMutex_);
            inFlight_.erase(key);
        }
        if (tile.valid) {
            std::lock_guard<std::mutex> lk(doneMutex_);
            doneQueue_.push_back(std::move(tile));
        }
    }
}

bool TileFetcher::loadOrDownload(const std::wstring& host,
                                 const std::wstring& urlPath,
                                 const std::string& cachePath,
                                 std::vector<uint8_t>& outBytes,
                                 const std::wstring& referer) {
    if (readFileBytes(cachePath, outBytes)) {
        return true;
    }
#ifdef _WIN32
    if (httpsGetBytes(host, urlPath, referer, outBytes)) {
        writeFileBytesAtomic(cachePath, outBytes);
        return true;
    }
#endif
    return false;
}

DecodedTile TileFetcher::fetchAndDecode(TileKey key) {
    const std::string zStr = std::to_string(key.z);
    const std::string xStr = std::to_string(key.x);
    const std::string yStr = std::to_string(key.y);

    const std::string demCache = cacheDir_ + "/" + zStr + "/dem_" + xStr + "_" + yStr + ".png";
    const std::wstring demUrl = L"/elevation-tiles-prod/terrarium/" +
                                std::to_wstring(key.z) + L"/" +
                                std::to_wstring(key.x) + L"/" +
                                std::to_wstring(key.y) + L".png";

    std::vector<uint8_t> demBytes;
    if (!loadOrDownload(L"s3.amazonaws.com", demUrl, demCache, demBytes, L"")) {
        return DecodedTile{key};
    }
    return decodeTilePayloads(key, demBytes);
}

#endif // __EMSCRIPTEN__

} // namespace increation
