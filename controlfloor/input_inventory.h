// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <json.hpp>
#include <stdexcept>
#include <string>

namespace controlfloor {
// The compatibility aliases in the hardware service are NOT Bluetooth UUIDs.
// Keep transport-specific inventory translation at this boundary.
inline bool controllerInventory(const nlohmann::json &value) {
    return value.value("provider", "") == "usb-controller";
}
inline std::string inputID(const nlohmann::json &device, bool controller) {
    return device.value(controller ? "id" : "bluetoothHost", "");
}
inline nlohmann::json controllerMouse(const nlohmann::json &device) {
    using J = nlohmann::json;
    J geometry = J::object();
    // Older controller builds expose candidates but not the active dimensions.
    // Only use their dimensions when every candidate agrees; never guess which
    // profile is active when they describe different screen sizes.
    for (const auto &p : device.value("settings", J::object()).value("profiles", J::array())) {
        J next = {{"width",p.at("width")},{"height",p.at("height")}};
        if (!geometry.empty() && next != geometry) {
            geometry = J::object(); break;
        }
        geometry = next;
    }
    if (device.contains("logicalWidth") && device.contains("logicalHeight"))
        geometry = {{"width",device["logicalWidth"]},{"height",device["logicalHeight"]}};
    if (device.value("ready",false) && geometry.empty())
        throw std::runtime_error("Controller must expose active logicalWidth/logicalHeight (ambiguous or missing profile geometry)");
    return {{"logicalWidth",geometry.value("width",375.0)},
            {"logicalHeight",geometry.value("height",667.0)},
            {"down",device.value("buttons",0)!=0},
            {"calibrating",device.value("calibrating",false)},
            {"capture",{{"state","unavailable"}}}};
}
} // namespace controlfloor
