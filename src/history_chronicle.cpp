#include "increation/history_chronicle.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <variant>

namespace increation {

namespace {

struct JsonValue;
using JsonArray = std::vector<JsonValue>;
using JsonObject = std::map<std::string, JsonValue>;

struct JsonValue {
    std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject> data{nullptr};

    [[nodiscard]] bool isObject() const noexcept { return std::holds_alternative<JsonObject>(data); }
    [[nodiscard]] bool isArray() const noexcept { return std::holds_alternative<JsonArray>(data); }
    [[nodiscard]] bool isString() const noexcept { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool isNumber() const noexcept { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool isBool() const noexcept { return std::holds_alternative<bool>(data); }

    [[nodiscard]] const JsonObject& asObject() const { return std::get<JsonObject>(data); }
    [[nodiscard]] const JsonArray& asArray() const { return std::get<JsonArray>(data); }
    [[nodiscard]] std::string asString(const std::string& fallback = "") const {
        return isString() ? std::get<std::string>(data) : fallback;
    }
    [[nodiscard]] double asDouble(double fallback = 0.0) const {
        return isNumber() ? std::get<double>(data) : fallback;
    }
    [[nodiscard]] int32_t asInt(int32_t fallback = 0) const {
        return isNumber() ? static_cast<int32_t>(std::get<double>(data)) : fallback;
    }
    [[nodiscard]] bool asBool(bool fallback = false) const {
        return isBool() ? std::get<bool>(data) : fallback;
    }
    [[nodiscard]] const JsonValue* find(const std::string& key) const {
        if (!isObject()) return nullptr;
        const auto& obj = asObject();
        auto it = obj.find(key);
        return (it != obj.end()) ? &it->second : nullptr;
    }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(std::string src) : s_(std::move(src)) {}

    bool parse(JsonValue& out, std::string& err) {
        skipWs();
        if (!parseValue(out, err)) return false;
        skipWs();
        if (pos_ != s_.size()) {
            err = "Unexpected trailing characters in JSON";
            return false;
        }
        return true;
    }

private:
    std::string s_;
    size_t pos_{0};

    void skipWs() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) {
            ++pos_;
        }
    }

    bool parseValue(JsonValue& out, std::string& err) {
        skipWs();
        if (pos_ >= s_.size()) {
            err = "Unexpected end of JSON";
            return false;
        }
        const char c = s_[pos_];
        if (c == '{') return parseObject(out, err);
        if (c == '[') return parseArray(out, err);
        if (c == '"') {
            std::string str;
            if (!parseString(str, err)) return false;
            out.data = std::move(str);
            return true;
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.data = true;
            return true;
        }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.data = false;
            return true;
        }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.data = nullptr;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber(out, err);
        }
        err = std::string("Unexpected JSON token '") + c + "'";
        return false;
    }

    bool parseObject(JsonValue& out, std::string& err) {
        ++pos_; // '{'
        JsonObject obj;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out.data = std::move(obj);
            return true;
        }
        while (pos_ < s_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key, err)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                err = "Expected ':' after JSON key '" + key + "'";
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parseValue(val, err)) return false;
            obj[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                out.data = std::move(obj);
                return true;
            }
            err = "Expected ',' or '}' in JSON object";
            return false;
        }
        err = "Unterminated JSON object";
        return false;
    }

    bool parseArray(JsonValue& out, std::string& err) {
        ++pos_; // '['
        JsonArray arr;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out.data = std::move(arr);
            return true;
        }
        while (pos_ < s_.size()) {
            JsonValue val;
            if (!parseValue(val, err)) return false;
            arr.push_back(std::move(val));
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                out.data = std::move(arr);
                return true;
            }
            err = "Expected ',' or ']' in JSON array";
            return false;
        }
        err = "Unterminated JSON array";
        return false;
    }

    bool parseString(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            err = "Expected '\"' for JSON string";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\' && pos_ < s_.size()) {
                char esc = s_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "Unterminated JSON string";
        return false;
    }

    bool parseNumber(JsonValue& out, std::string& err) {
        const char* start = s_.c_str() + pos_;
        char* endPtr = nullptr;
        double v = std::strtod(start, &endPtr);
        if (endPtr == start) {
            err = "Invalid JSON number";
            return false;
        }
        pos_ = static_cast<size_t>(endPtr - s_.c_str());
        out.data = v;
        return true;
    }
};

SettlementTier parseTier(const std::string& s) noexcept {
    if (s == "Camp") return SettlementTier::Camp;
    if (s == "Hamlet") return SettlementTier::Hamlet;
    if (s == "Town") return SettlementTier::Town;
    if (s == "Citadel") return SettlementTier::Citadel;
    if (s == "Metropolis") return SettlementTier::Metropolis;
    if (s == "Ruins") return SettlementTier::Ruins;
    return SettlementTier::Inactive;
}

CultureStyle parseCulture(const std::string& s) noexcept {
    if (s == "PrehistoricMegalith") return CultureStyle::PrehistoricMegalith;
    if (s == "MesopotamianMudbrick") return CultureStyle::MesopotamianMudbrick;
    if (s == "EgyptianMonumental") return CultureStyle::EgyptianMonumental;
    if (s == "GrecoRomanClassical") return CultureStyle::GrecoRomanClassical;
    if (s == "CelticNordicTimber") return CultureStyle::CelticNordicTimber;
    if (s == "EastAsianPagoda") return CultureStyle::EastAsianPagoda;
    if (s == "SouthAsianTemple") return CultureStyle::SouthAsianTemple;
    if (s == "IslamicDome") return CultureStyle::IslamicDome;
    if (s == "MesoamericanPyramid") return CultureStyle::MesoamericanPyramid;
    if (s == "MedievalEuropeanStone") return CultureStyle::MedievalEuropeanStone;
    if (s == "EarlyModernColonial") return CultureStyle::EarlyModernColonial;
    if (s == "IndustrialModern") return CultureStyle::IndustrialModern;
    return CultureStyle::None;
}

WonderId parseWonder(const std::string& s) noexcept {
    if (s == "GreatPyramids") return WonderId::GreatPyramids;
    if (s == "LighthouseAlex") return WonderId::LighthouseAlex;
    if (s == "Parthenon") return WonderId::Parthenon;
    if (s == "Colosseum") return WonderId::Colosseum;
    if (s == "HagiaSophia") return WonderId::HagiaSophia;
    if (s == "GreatWall") return WonderId::GreatWall;
    if (s == "Petra") return WonderId::Petra;
    if (s == "AngkorWat") return WonderId::AngkorWat;
    if (s == "MachuPicchu") return WonderId::MachuPicchu;
    if (s == "Stonehenge") return WonderId::Stonehenge;
    if (s == "SecondTemple") return WonderId::SecondTemple;
    if (s == "CothonCarthage") return WonderId::CothonCarthage;
    if (s == "ZigguratOfUr") return WonderId::ZigguratOfUr;
    if (s == "FirstTemple") return WonderId::FirstTemple;
    if (s == "IshtarGate") return WonderId::IshtarGate;
    if (s == "MountSinai") return WonderId::MountSinai;
    if (s == "TempleOfArtemis") return WonderId::TempleOfArtemis;
    return WonderId::None;
}

TerrainMutationOp parseMutationOp(const std::string& s) noexcept {
    if (s == "CarveCanal") return TerrainMutationOp::CarveCanal;
    if (s == "LandReclaim") return TerrainMutationOp::LandReclaim;
    if (s == "FloodBasin") return TerrainMutationOp::FloodBasin;
    return TerrainMutationOp::VolcanicBlight;
}

uint32_t parseHexRGBA(const std::string& s) noexcept {
    if (s.empty()) return 0x8B2E2EFFu;
    try {
        return static_cast<uint32_t>(std::stoul(s, nullptr, 16));
    } catch (...) {
        return 0x8B2E2EFFu;
    }
}

} // namespace

std::optional<PoiKeyframe> HistoricalPoi::evaluateAt(HistoricalYear year) const {
    if (keyframes.empty()) {
        return std::nullopt;
    }

    const PoiKeyframe* active = nullptr;
    for (const auto& kf : keyframes) {
        if (kf.year <= year) {
            active = &kf;
        } else {
            break;
        }
    }

    if (!active || active->tier == SettlementTier::Inactive) {
        return std::nullopt;
    }
    return *active;
}

void HistoryChronicle::clear() {
    pois_.clear();
    routes_.clear();
    empires_.clear();
    mutations_.clear();
    events_.clear();
}

void HistoryChronicle::addPoi(HistoricalPoi poi) {
    std::sort(poi.keyframes.begin(), poi.keyframes.end(),
              [](const PoiKeyframe& a, const PoiKeyframe& b) { return a.year < b.year; });
    pois_.push_back(std::move(poi));
}

void HistoryChronicle::addRoute(TradeRouteEdge route) {
    routes_.push_back(std::move(route));
}

void HistoryChronicle::addEmpire(EmpireTerritory empire) {
    empires_.push_back(std::move(empire));
}

void HistoryChronicle::addMutation(HistoricalTerrainMutation mutation) {
    mutations_.push_back(std::move(mutation));
}

void HistoryChronicle::addEvent(HistoricalEvent ev) {
    events_.push_back(std::move(ev));
    std::sort(events_.begin(), events_.end(),
              [](const HistoricalEvent& a, const HistoricalEvent& b) { return a.year < b.year; });
}

const HistoricalPoi* HistoryChronicle::findPoiById(const std::string& id) const noexcept {
    for (const auto& poi : pois_) {
        if (poi.id == id) return &poi;
    }
    return nullptr;
}

bool HistoryChronicle::loadFromJsonFile(const std::string& filePath, std::string* outError) {
    std::ifstream ifs(filePath);
    if (!ifs) {
        if (outError) *outError = "Could not open chronicle JSON file: " + filePath;
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();

    JsonValue root;
    std::string parseErr;
    MiniJsonParser parser(ss.str());
    if (!parser.parse(root, parseErr) || !root.isObject()) {
        if (outError) *outError = parseErr.empty() ? "Chronicle JSON root must be an object" : parseErr;
        return false;
    }

    clear();

    if (const auto* poisVal = root.find("pois"); poisVal && poisVal->isArray()) {
        for (const auto& item : poisVal->asArray()) {
            if (!item.isObject()) continue;
            HistoricalPoi poi{};
            if (auto* v = item.find("id")) poi.id = v->asString();
            if (auto* v = item.find("lat")) poi.location.latDeg = v->asDouble();
            if (auto* v = item.find("lon")) poi.location.lonDeg = v->asDouble();
            if (auto* v = item.find("seed")) poi.seed = static_cast<uint32_t>(v->asInt());

            if (auto* kfs = item.find("keyframes"); kfs && kfs->isArray()) {
                for (const auto& kfVal : kfs->asArray()) {
                    if (!kfVal.isObject()) continue;
                    PoiKeyframe kf{};
                    if (auto* v = kfVal.find("year")) kf.year = v->asInt();
                    if (auto* v = kfVal.find("name")) kf.name = v->asString();
                    if (auto* v = kfVal.find("subtitle")) kf.subtitle = v->asString();
                    if (auto* v = kfVal.find("tier")) kf.tier = parseTier(v->asString());
                    if (auto* v = kfVal.find("culture")) kf.culture = parseCulture(v->asString());
                    if (auto* v = kfVal.find("wonder")) kf.wonder = parseWonder(v->asString());
                    if (auto* v = kfVal.find("scriptureRef")) kf.scriptureRef = v->asString();
                    if (auto* v = kfVal.find("historicalNote")) kf.historicalNote = v->asString();
                    poi.keyframes.push_back(std::move(kf));
                }
            }
            addPoi(std::move(poi));
        }
    }

    if (const auto* routesVal = root.find("routes"); routesVal && routesVal->isArray()) {
        for (const auto& item : routesVal->asArray()) {
            if (!item.isObject()) continue;
            TradeRouteEdge edge{};
            if (auto* v = item.find("id")) edge.id = v->asString();
            if (auto* v = item.find("name")) edge.name = v->asString();
            if (auto* v = item.find("from")) edge.fromPoiId = v->asString();
            if (auto* v = item.find("to")) edge.toPoiId = v->asString();
            if (auto* wps = item.find("waypoints"); wps && wps->isArray()) {
                for (const auto& wp : wps->asArray()) {
                    if (wp.isString()) edge.waypointPoiIds.push_back(wp.asString());
                }
            }
            if (auto* v = item.find("startYear")) edge.startYear = v->asInt();
            if (auto* v = item.find("endYear")) edge.endYear = v->asInt(9999);
            if (auto* v = item.find("isMaritime")) edge.isMaritime = v->asBool(false);
            if (auto* v = item.find("isRoyalHighway")) edge.isRoyalHighway = v->asBool(true);
            if (auto* v = item.find("isJourney")) edge.isJourney = v->asBool(false);
            if (auto* v = item.find("scriptureRef")) edge.scriptureRef = v->asString();
            if (auto* v = item.find("historicalNote")) edge.historicalNote = v->asString();
            addRoute(std::move(edge));
        }
    }

    if (const auto* empiresVal = root.find("empires"); empiresVal && empiresVal->isArray()) {
        for (const auto& item : empiresVal->asArray()) {
            if (!item.isObject()) continue;
            EmpireTerritory emp{};
            if (auto* v = item.find("id")) emp.id = v->asString();
            if (auto* v = item.find("displayName")) emp.displayName = v->asString();
            if (auto* v = item.find("startYear")) emp.startYear = v->asInt();
            if (auto* v = item.find("endYear")) emp.endYear = v->asInt(9999);
            if (auto* v = item.find("defaultCulture")) emp.defaultCulture = parseCulture(v->asString());
            if (auto* v = item.find("bannerColorRGBA")) emp.bannerColorRGBA = parseHexRGBA(v->asString());
            if (auto* anc = item.find("bannerAnchor"); anc && anc->isObject()) {
                if (auto* v = anc->find("lat")) emp.bannerAnchor.latDeg = v->asDouble();
                if (auto* v = anc->find("lon")) emp.bannerAnchor.lonDeg = v->asDouble();
            }
            if (auto* poly = item.find("boundaryPolygon"); poly && poly->isArray()) {
                for (const auto& pt : poly->asArray()) {
                    if (!pt.isObject()) continue;
                    LatLon ll{};
                    if (auto* v = pt.find("lat")) ll.latDeg = v->asDouble();
                    if (auto* v = pt.find("lon")) ll.lonDeg = v->asDouble();
                    emp.boundaryPolygon.push_back(ll);
                }
            }
            addEmpire(std::move(emp));
        }
    }

    if (const auto* mutsVal = root.find("mutations"); mutsVal && mutsVal->isArray()) {
        for (const auto& item : mutsVal->asArray()) {
            if (!item.isObject()) continue;
            HistoricalTerrainMutation mut{};
            if (auto* v = item.find("id")) mut.id = v->asString();
            if (auto* v = item.find("description")) mut.description = v->asString();
            if (auto* v = item.find("triggerYear")) mut.triggerYear = v->asInt();
            if (auto* v = item.find("op")) mut.op = parseMutationOp(v->asString());
            if (auto* ctr = item.find("center"); ctr && ctr->isObject()) {
                if (auto* v = ctr->find("lat")) mut.center.latDeg = v->asDouble();
                if (auto* v = ctr->find("lon")) mut.center.lonDeg = v->asDouble();
            }
            if (auto* v = item.find("radiusKm")) mut.radiusKm = static_cast<float>(v->asDouble(15.0));
            addMutation(std::move(mut));
        }
    }

    if (const auto* eventsVal = root.find("events"); eventsVal && eventsVal->isArray()) {
        for (const auto& item : eventsVal->asArray()) {
            if (!item.isObject()) continue;
            HistoricalEvent ev{};
            if (auto* v = item.find("id")) ev.id = v->asString();
            if (auto* v = item.find("year")) ev.year = v->asInt();
            if (auto* v = item.find("endYear")) ev.endYear = v->asInt(ev.year);
            if (auto* v = item.find("title")) ev.title = v->asString();
            if (auto* v = item.find("region")) ev.region = v->asString();
            if (auto* v = item.find("lat")) ev.location.latDeg = v->asDouble();
            if (auto* v = item.find("lon")) ev.location.lonDeg = v->asDouble();
            if (auto* v = item.find("poiId")) ev.poiId = v->asString();
            if (auto* v = item.find("scriptureRef")) ev.scriptureRef = v->asString();
            if (auto* v = item.find("summary")) ev.summary = v->asString();
            if (auto* v = item.find("isWorldwide")) ev.isWorldwide = v->asBool(false);
            addEvent(std::move(ev));
        }
    }

    return true;
}

WorldEpochSnapshot HistoryChronicle::evaluateAtYear(HistoricalYear year,
                                                    const MapProjection& projection) const {
    WorldEpochSnapshot snap{};
    snap.year = year;

    for (const auto& poi : pois_) {
        if (auto state = poi.evaluateAt(year); state.has_value()) {
            ResolvedPoi resolved{};
            resolved.id = poi.id;
            resolved.location = poi.location;
            resolved.worldPos = projection.latLonToWorld(poi.location);
            resolved.seed = poi.seed;
            resolved.state = std::move(*state);
            snap.activePois.push_back(std::move(resolved));
        }
    }

    for (const auto& route : routes_) {
        if (route.isActiveAt(year)) {
            snap.activeRoutes.push_back(route);
        }
    }

    for (const auto& empire : empires_) {
        if (empire.isActiveAt(year)) {
            snap.activeEmpires.push_back(empire);
        }
    }

    for (const auto& mut : mutations_) {
        if (mut.isActiveAt(year)) {
            snap.activeMutations.push_back(mut);
        }
    }

    for (const auto& ev : events_) {
        if (ev.isActiveNear(year)) {
            snap.activeEvents.push_back(ev);
        }
    }

    return snap;
}

} // namespace increation
