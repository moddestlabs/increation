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

DecodedTile decodeTilePayloads(TileKey key,
                               const std::vector<uint8_t>& demBytes,
                               const std::vector<uint8_t>* satBytes) {
    DecodedTile out;
    out.key = key;
    if (demBytes.empty()) return out;

    int dw = 0, dh = 0, dch = 0;
    stbi_uc* demRgb = stbi_load_from_memory(demBytes.data(), static_cast<int>(demBytes.size()), &dw, &dh, &dch, 3);
    int sw = 0, sh = 0, sch = 0;
    stbi_uc* satRgba = (satBytes && !satBytes->empty())
        ? stbi_load_from_memory(satBytes->data(), static_cast<int>(satBytes->size()), &sw, &sh, &sch, 4)
        : nullptr;

    if (!demRgb || dw != 256 || dh != 256) {
        if (demRgb) stbi_image_free(demRgb);
        if (satRgba) stbi_image_free(satRgba);
        return out;
    }

    constexpr uint32_t kDim = 256;
    constexpr size_t kPixels = kDim * kDim;
    out.width = kDim;
    out.height = kDim;
    out.heightsM.resize(kPixels);
    out.albedoRgba.resize(kPixels * 4u);
    out.waterMask.resize(kPixels, 0);

    // Decode AWS Terrarium RGB -> float32 meters
    for (size_t i = 0; i < kPixels; ++i) {
        const float r = static_cast<float>(demRgb[i * 3u + 0u]);
        const float g = static_cast<float>(demRgb[i * 3u + 1u]);
        const float b = static_cast<float>(demRgb[i * 3u + 2u]);
        out.heightsM[i] = (r * 256.0f + g + b / 256.0f) - 32768.0f;
    }

    if (satRgba && sw == 256 && sh == 256) {
        std::copy(satRgba, satRgba + kPixels * 4u, out.albedoRgba.begin());
    } else {
        // Fallback warm hypsometric tint if imagery is unavailable offline
        for (size_t i = 0; i < kPixels; ++i) {
            const float h = out.heightsM[i];
            if (h <= 0.0f) {
                out.albedoRgba[i * 4u + 0u] = 28;
                out.albedoRgba[i * 4u + 1u] = 68;
                out.albedoRgba[i * 4u + 2u] = 88;
                out.albedoRgba[i * 4u + 3u] = 255;
            } else {
                const float t = std::clamp(h / 2600.0f, 0.0f, 1.0f);
                out.albedoRgba[i * 4u + 0u] = static_cast<uint8_t>(142.0f + 78.0f * t);
                out.albedoRgba[i * 4u + 1u] = static_cast<uint8_t>(138.0f + 62.0f * t);
                out.albedoRgba[i * 4u + 2u] = static_cast<uint8_t>(112.0f + 68.0f * t);
                out.albedoRgba[i * 4u + 3u] = 255;
            }
        }
    }

    // Build clean water mask (oceans + flat dark-blue inland rift lakes like Sea of Galilee / Dead Sea)
    for (uint32_t y = 0; y < kDim; ++y) {
        for (uint32_t x = 0; x < kDim; ++x) {
            const size_t i = static_cast<size_t>(y) * kDim + x;
            const float elev = out.heightsM[i];
            const float hL = out.heightsM[static_cast<size_t>(y) * kDim + (x > 0 ? x - 1 : x)];
            const float hR = out.heightsM[static_cast<size_t>(y) * kDim + (x + 1 < kDim ? x + 1 : x)];
            const float hU = out.heightsM[static_cast<size_t>(y > 0 ? y - 1 : y) * kDim + x];
            const float hD = out.heightsM[static_cast<size_t>(y + 1 < kDim ? y + 1 : y) * kDim + x];
            const float slope = std::hypot(hR - hL, hD - hU) * 0.5f;

            const float r = static_cast<float>(out.albedoRgba[i * 4u + 0u]) / 255.0f;
            const float g = static_cast<float>(out.albedoRgba[i * 4u + 1u]) / 255.0f;
            const float b = static_cast<float>(out.albedoRgba[i * 4u + 2u]) / 255.0f;
            const float luma = 0.299f * r + 0.587f * g + 0.114f * b;

            const bool isDarkWater = (luma < 0.24f) && (b >= r * 0.94f) && (slope < 3.0f);
            const bool isDeepSea = (elev <= -2.0f) && (slope < 8.0f) && (luma < 0.32f) && (b >= r * 0.88f);
            out.waterMask[i] = (isDarkWater || isDeepSea) ? 255u : 0u;
        }
    }

    stbi_image_free(demRgb);
    stbi_image_free(satRgba);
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
    bool demDone = false;
    bool demOk = false;
    std::vector<uint8_t> demBytes;
    bool satDone = false;
    bool satOk = false;
    std::vector<uint8_t> satBytes;
};

struct WebFetchCtx {
    std::shared_ptr<PendingWebTile> tile;
    bool isDem = false;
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

    constexpr size_t kMaxConcurrentTiles = 10;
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
        const std::string satUrl = "https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/" +
                                   zStr + "/" + yStr + "/" + xStr;

        auto launch = [&](const std::string& url, bool isDem) {
            emscripten_fetch_attr_t attr;
            emscripten_fetch_attr_init(&attr);
            std::strcpy(attr.requestMethod, "GET");
            attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
            attr.userData = new WebFetchCtx{pending, isDem};
            attr.onsuccess = [](emscripten_fetch_t* f) {
                // Delegate via static helper
                auto* ctx = static_cast<WebFetchCtx*>(f->userData);
                auto pendingTile = ctx ? ctx->tile : nullptr;
                const bool dem = ctx ? ctx->isDem : false;
                delete ctx;

                if (pendingTile && pendingTile->state && pendingTile->state->alive) {
                    if (dem) {
                        pendingTile->demDone = true;
                        if (f->data && f->numBytes > 0) {
                            pendingTile->demOk = true;
                            pendingTile->demBytes.assign(
                                reinterpret_cast<const uint8_t*>(f->data),
                                reinterpret_cast<const uint8_t*>(f->data) + f->numBytes);
                        }
                    } else {
                        pendingTile->satDone = true;
                        if (f->data && f->numBytes > 0) {
                            pendingTile->satOk = true;
                            pendingTile->satBytes.assign(
                                reinterpret_cast<const uint8_t*>(f->data),
                                reinterpret_cast<const uint8_t*>(f->data) + f->numBytes);
                        }
                    }

                    if (pendingTile->demDone && pendingTile->satDone) {
                        TileFetcher* owner = pendingTile->state->owner;
                        if (pendingTile->state->activeTiles > 0) --pendingTile->state->activeTiles;
                        if (owner) {
                            owner->inFlight_.erase(pendingTile->key);
                            if (pendingTile->demOk) {
                                DecodedTile decoded = decodeTilePayloads(
                                    pendingTile->key,
                                    pendingTile->demBytes,
                                    pendingTile->satOk ? &pendingTile->satBytes : nullptr);
                                if (decoded.valid) {
                                    owner->doneQueue_.push_back(std::move(decoded));
                                }
                            }
                            owner->pumpWebQueue();
                        }
                    }
                }
                emscripten_fetch_close(f);
            };
            attr.onerror = [](emscripten_fetch_t* f) {
                auto* ctx = static_cast<WebFetchCtx*>(f->userData);
                auto pendingTile = ctx ? ctx->tile : nullptr;
                const bool dem = ctx ? ctx->isDem : false;
                delete ctx;

                if (pendingTile && pendingTile->state && pendingTile->state->alive) {
                    if (dem) pendingTile->demDone = true;
                    else pendingTile->satDone = true;

                    if (pendingTile->demDone && pendingTile->satDone) {
                        TileFetcher* owner = pendingTile->state->owner;
                        if (pendingTile->state->activeTiles > 0) --pendingTile->state->activeTiles;
                        if (owner) {
                            owner->inFlight_.erase(pendingTile->key);
                            if (pendingTile->demOk) {
                                DecodedTile decoded = decodeTilePayloads(
                                    pendingTile->key,
                                    pendingTile->demBytes,
                                    pendingTile->satOk ? &pendingTile->satBytes : nullptr);
                                if (decoded.valid) {
                                    owner->doneQueue_.push_back(std::move(decoded));
                                }
                            }
                            owner->pumpWebQueue();
                        }
                    }
                }
                emscripten_fetch_close(f);
            };
            emscripten_fetch(&attr, url.c_str());
        };
        launch(demUrl, true);
        launch(satUrl, false);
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
    const std::string satCache = cacheDir_ + "/" + zStr + "/s2_" + xStr + "_" + yStr + ".jpg";

    const std::wstring demUrl = L"/elevation-tiles-prod/terrarium/" +
                                std::to_wstring(key.z) + L"/" +
                                std::to_wstring(key.x) + L"/" +
                                std::to_wstring(key.y) + L".png";
    const std::wstring satUrl = L"/wmts/1.0.0/s2cloudless_3857/default/g/" +
                                std::to_wstring(key.z) + L"/" +
                                std::to_wstring(key.y) + L"/" +
                                std::to_wstring(key.x) + L".jpg";

    std::vector<uint8_t> demBytes;
    std::vector<uint8_t> satBytes;
    if (!loadOrDownload(L"s3.amazonaws.com", demUrl, demCache, demBytes, L"")) {
        return DecodedTile{key};
    }
    const bool hasSat = loadOrDownload(L"a.s2maps-tiles.eu", satUrl, satCache, satBytes, L"https://s2maps.eu/");
    return decodeTilePayloads(key, demBytes, hasSat ? &satBytes : nullptr);
}

#endif // __EMSCRIPTEN__

} // namespace increation
