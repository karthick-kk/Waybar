#include "modules/launcher_menu.hpp"

#include <gtk/gtk.h>

#include <spdlog/spdlog.h>

#include <stdexcept>
#include <utility>

#include "util/command.hpp"
#include "util/json.hpp"

namespace waybar::modules {
namespace {

// Depth guard so a hand-edited circular/abnormally deep file cannot stack-overflow.
constexpr int kMaxMenuDepth = 8;

std::vector<LauncherItem> parseEntry(const Json::Value& json, const std::string& where, int depth) {
  if (!json.isObject()) {
    spdlog::warn("launcher: skipping {} (not an object)", where);
    return {};
  }
  if (depth > kMaxMenuDepth) {
    spdlog::warn("launcher: skipping {} (deeper than {} levels)", where, kMaxMenuDepth);
    return {};
  }
  if (json.get("separator", false).asBool()) {
    LauncherItem sep;
    sep.separator = true;
    return {sep};
  }
  const std::string label = json.get("label", "").asString();
  if (label.empty()) {
    spdlog::warn("launcher: skipping {} (missing or empty label)", where);
    return {};
  }
  LauncherItem item;
  item.label = label;
  item.command = json.get("command", "").asString();
  const Json::Value& sub = json["submenu"];
  if (!sub.empty()) {
    if (!sub.isArray()) {
      spdlog::warn("launcher: '{}' submenu is not an array, dropped", label);
    } else {
      for (size_t i = 0; i < sub.size(); ++i) {
        auto children =
            parseEntry(sub[static_cast<int>(i)], where + "[" + std::to_string(i) + "]", depth + 1);
        item.submenu.insert(item.submenu.end(), std::make_move_iterator(children.begin()),
                            std::make_move_iterator(children.end()));
      }
    }
  }
  return {item};
}

}  // namespace

std::vector<LauncherItem> parseLauncherMenu(const std::string& rawJson) {
  util::JsonParser parser;
  Json::Value root = parser.parse(rawJson);  // throws on invalid JSON
  if (!root.isObject() || !root["items"].isArray()) {
    throw std::runtime_error("launcher menu: root must be {\"items\": [...]}");
  }
  std::vector<LauncherItem> items;
  const Json::Value& arr = root["items"];
  for (size_t i = 0; i < arr.size(); ++i) {
    auto parsed = parseEntry(arr[static_cast<int>(i)], "items[" + std::to_string(i) + "]", 0);
    items.insert(items.end(), std::make_move_iterator(parsed.begin()),
                 std::make_move_iterator(parsed.end()));
  }
  if (items.empty()) {
    throw std::runtime_error("launcher menu: no valid items found");
  }
  return items;
}

namespace {
// Runs a launcher item's command detached via /bin/sh, mirroring
// ALabel::handleGtkMenuEvent (which is protected and unreachable here). The
// command string is owned by the GClosure and freed with it.
void runCommand(GtkMenuItem* /*item*/, gpointer data) {
  waybar::util::command::forkExec(static_cast<char*>(data));
}
}  // namespace

void buildMenuTree(GtkWidget* menu, const std::vector<LauncherItem>& items) {
  for (const auto& item : items) {
    if (item.separator) {
      gtk_container_add(GTK_CONTAINER(menu), gtk_separator_menu_item_new());
      continue;
    }
    GtkWidget* mi = gtk_menu_item_new_with_label(item.label.c_str());
    if (!item.command.empty()) {
      g_signal_connect_data(mi, "activate", G_CALLBACK(runCommand),
                            g_strdup(item.command.c_str()), (GClosureNotify)g_free,
                            (GConnectFlags)0);
    }
    if (!item.submenu.empty()) {
      GtkWidget* sub = gtk_menu_new();
      buildMenuTree(sub, item.submenu);
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(mi), sub);
    }
    gtk_container_add(GTK_CONTAINER(menu), mi);
  }
}

}  // namespace waybar::modules
