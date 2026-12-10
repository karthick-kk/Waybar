#pragma once

#include <gtk/gtk.h>

#include <json/json.h>

#include <string>
#include <vector>

namespace waybar::modules {

// One entry in the launcher menu: a separator, a leaf that runs `command`, or
// a group whose children live in `submenu`.
struct LauncherItem {
  bool separator = false;
  std::string label;
  std::string command;
  std::vector<LauncherItem> submenu;
};

// Parse the launcher menu definition from `rawJson` ({"items": [...]}). Pure:
// no GTK, no I/O, so it can be unit-tested headless. Throws std::runtime_error
// when the JSON is invalid, the root is not {"items": [...]}, or no valid items
// remain. Structurally broken *entries* are skipped with a warning so one typo
// cannot freeze the whole menu; a separator may only appear as an object with
// {"separator": true}.
std::vector<LauncherItem> parseLauncherMenu(const std::string& rawJson);

// Populate the GtkMenu `menu` with one menu item per `items` entry:
// separators, labelled leaves (whose `command` runs detached via /bin/sh on
// activate), and submenus (recursing). The caller owns `menu`.
void buildMenuTree(GtkWidget* menu, const std::vector<LauncherItem>& items);

}  // namespace waybar::modules
