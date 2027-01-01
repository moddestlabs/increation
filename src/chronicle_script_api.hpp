#pragma once

#include "increation/chronicle_bridge.hpp"
#include "script/script_engine.hpp"

#include <functional>

namespace increation {

/**
 * Attaches Increation's historical chronicle.* Eatscript bindings and POI/year
 * lookup callbacks to a generic ScriptHostContext, keeping engine/script
 * completely independent of HistoryChronicle & ChronicleBridge.
 */
void attachChronicleScriptApi(seas::ScriptHostContext& ctx,
                              ChronicleBridge* bridge,
                              std::function<void()> onChronicleDirty = nullptr);

} // namespace increation
