#pragma once

#include <json/json.h>

#include <optional>
#include <string>
#include <utility>

// Test seam: declarations of the pure helpers in src/modules/kiro_usage.cpp so
// the unit tests link the real production definitions (not a copy).
namespace waybar::modules {
std::optional<std::string> parseWhoamiOutput(const std::string& raw);
std::optional<std::string> selectProfileArn(
    const Json::Value& profiles, const std::string& overrideName,
    const std::optional<std::pair<std::string, std::string>>& active);
}  // namespace waybar::modules
