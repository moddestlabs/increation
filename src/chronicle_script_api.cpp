#include "chronicle_script_api.hpp"

#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace increation {

namespace {

using eatsbits::eatscript::Value;
using eatsbits::eatscript::resolveArg;

Value poiToDict(const HistoricalPoi& poi, const PoiKeyframe& kf) {
    std::map<std::string, Value> d;
    d["id"] = Value(poi.id);
    d["name"] = Value(kf.name);
    d["subtitle"] = Value(kf.subtitle);
    d["lat"] = Value(poi.location.latDeg);
    d["lon"] = Value(poi.location.lonDeg);
    d["year"] = Value(static_cast<int>(kf.year));
    d["scripture_ref"] = Value(kf.scriptureRef);
    d["note"] = Value(kf.historicalNote);
    return Value(std::move(d));
}

} // namespace

void attachChronicleScriptApi(seas::ScriptHostContext& ctx,
                              ChronicleBridge* bridge,
                              std::function<void()> onChronicleDirty) {
    ctx.onResolveNamedPoint = [bridge](const std::string& id, seas::GeoPoint& outPos) -> bool {
        if (!bridge || !bridge->isLoaded()) return false;
        for (const auto& poi : bridge->chronicle().pois()) {
            if (poi.id == id) {
                outPos = {poi.location.latDeg, poi.location.lonDeg};
                return true;
            }
        }
        return false;
    };

    ctx.onGetInitialYear = [bridge]() -> int32_t {
        return bridge ? bridge->currentYear() : -960;
    };

    ctx.onResolvePoiValue = [bridge](const std::string& poiId) -> Value {
        if (!bridge || !bridge->isLoaded()) return Value();
        for (const auto& poi : bridge->chronicle().pois()) {
            if (poi.id == poiId) {
                if (auto kf = poi.evaluateAt(bridge->currentYear())) {
                    return poiToDict(poi, *kf);
                }
            }
        }
        return Value();
    };

    ctx.onRegisterAppApi = [bridge, onChronicleDirty](eatsbits::eatscript::Evaluator& eval,
                                                      seas::ScriptEngine& engine) {
        eval.registerMemberFunction("chronicle", "load",
            [bridge, onChronicleDirty, &engine](const auto& args, const auto& kwargs) -> Value {
                const std::string raw = resolveArg(args, kwargs, 0, "path").asString();
                const std::string resolved = engine.resolvePath(raw);
                if (engine.hostContext().timeline) {
                    engine.hostContext().timeline->chroniclePath = resolved;
                }
                if (!bridge) return Value(false);
                std::string err;
                const bool ok = bridge->loadChronicle(resolved, &err);
                if (!ok && !err.empty()) {
                    std::cerr << "[Eatscript] chronicle.load error: " << err << "\n";
                }
                if (ok && onChronicleDirty) onChronicleDirty();
                return Value(ok);
            });

        eval.registerMemberFunction("chronicle", "set_year",
            [bridge, onChronicleDirty, &engine](const auto& args, const auto& kwargs) -> Value {
                const int32_t yr = static_cast<int32_t>(
                    resolveArg(args, kwargs, 0, "year", Value(-960)).asInt());
                engine.setLastYear(yr);
                if (bridge) {
                    bridge->setYear(yr, true);
                    if (onChronicleDirty) onChronicleDirty();
                }
                return Value(static_cast<int>(yr));
            });

        eval.registerMemberFunction("chronicle", "year",
            [bridge, &engine](const auto&, const auto&) -> Value {
                return Value(static_cast<int>(bridge ? bridge->currentYear() : engine.lastYear()));
            });

        eval.registerMemberFunction("chronicle", "poi",
            [bridge](const auto& args, const auto& kwargs) -> Value {
                if (!bridge || !bridge->isLoaded()) return Value();
                const std::string id = resolveArg(args, kwargs, 0, "id").asString();
                const int32_t yr = static_cast<int32_t>(
                    resolveArg(args, kwargs, 1, "year", Value(static_cast<int>(bridge->currentYear()))).asInt());
                for (const auto& poi : bridge->chronicle().pois()) {
                    if (poi.id == id) {
                        if (auto kf = poi.evaluateAt(yr)) {
                            return poiToDict(poi, *kf);
                        }
                        if (!poi.keyframes.empty()) {
                            return poiToDict(poi, poi.keyframes.front());
                        }
                    }
                }
                return Value();
            });

        eval.registerMemberFunction("chronicle", "pois",
            [bridge](const auto&, const auto&) -> Value {
                std::vector<Value> list;
                if (!bridge || !bridge->isLoaded()) return Value(std::move(list));
                const int32_t yr = bridge->currentYear();
                for (const auto& poi : bridge->chronicle().pois()) {
                    if (auto kf = poi.evaluateAt(yr)) {
                        list.push_back(poiToDict(poi, *kf));
                    }
                }
                return Value(std::move(list));
            });

        eval.registerMemberFunction("chronicle", "events",
            [bridge](const auto& args, const auto& kwargs) -> Value {
                std::vector<Value> list;
                if (!bridge || !bridge->isLoaded()) return Value(std::move(list));
                const int32_t yr = bridge->currentYear();
                const int32_t window = resolveArg(args, kwargs, 0, "window", Value(30)).asInt();
                for (const auto& ev : bridge->chronicle().events()) {
                    if (ev.isActiveNear(yr, window)) {
                        std::map<std::string, Value> d;
                        d["id"] = Value(ev.id);
                        d["title"] = Value(ev.title);
                        d["year"] = Value(static_cast<int>(ev.year));
                        d["region"] = Value(ev.region);
                        d["lat"] = Value(ev.location.latDeg);
                        d["lon"] = Value(ev.location.lonDeg);
                        d["scripture_ref"] = Value(ev.scriptureRef);
                        d["summary"] = Value(ev.summary);
                        list.push_back(Value(std::move(d)));
                    }
                }
                return Value(std::move(list));
            });

        eval.registerMemberFunction("chronicle", "show",
            [&engine](const auto& args, const auto& kwargs) -> Value {
                const bool empires = resolveArg(args, kwargs, 0, "empires", Value(true)).asBoolean(true);
                const bool routes = resolveArg(args, kwargs, 1, "routes", Value(true)).asBoolean(true);
                if (engine.hostContext().onSetVisibility) {
                    engine.hostContext().onSetVisibility(empires, routes);
                }
                return Value();
            });
    };
}

} // namespace increation
