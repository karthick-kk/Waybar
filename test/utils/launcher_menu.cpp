#include "modules/launcher_menu.hpp"

#include <gtk/gtk.h>

#if __has_include(<catch2/catch_test_macros.hpp>)
#include <catch2/catch_test_macros.hpp>
#else
#include <catch2/catch.hpp>
#endif

using waybar::modules::LauncherItem;
using waybar::modules::buildMenuTree;
using waybar::modules::parseLauncherMenu;

TEST_CASE("Launcher menu parses a flat list of commands", "[launcher]") {
  const std::string json = R"({
    "items": [
      {"label": "Terminal", "command": "kitty"},
      {"label": "Files", "command": "nautilus"}
    ]
  })";
  auto items = parseLauncherMenu(json);

  REQUIRE(items.size() == 2);
  CHECK(items[0].label == "Terminal");
  CHECK(items[0].command == "kitty");
  CHECK_FALSE(items[0].separator);
  REQUIRE(items[0].submenu.empty());
  CHECK(items[1].label == "Files");
  CHECK(items[1].command == "nautilus");
}

TEST_CASE("Launcher menu parses nested submenus and separators", "[launcher]") {
  const std::string json = R"({
    "items": [
      {"label": "Files", "command": "nautilus"},
      {"separator": true},
      {"label": "System", "submenu": [
        {"label": "Lock", "command": "swaylock"},
        {"label": "Power", "submenu": [
          {"label": "Suspend", "command": "systemctl suspend"},
          {"label": "Reboot", "command": "systemctl reboot"}
        ]}
      ]}
    ]
  })";
  auto items = parseLauncherMenu(json);

  REQUIRE(items.size() == 3);
  CHECK_FALSE(items[0].separator);
  REQUIRE(items[1].separator);
  CHECK(items[1].label.empty());
  CHECK(items[1].command.empty());

  const auto& system = items[2];
  CHECK(system.label == "System");
  CHECK(system.command.empty());
  REQUIRE(system.submenu.size() == 2);
  CHECK(system.submenu[0].label == "Lock");
  CHECK(system.submenu[0].command == "swaylock");
  REQUIRE(system.submenu[1].submenu.size() == 2);
  CHECK(system.submenu[1].submenu[0].label == "Suspend");
  CHECK(system.submenu[1].submenu[1].label == "Reboot");
}

TEST_CASE("Launcher menu treats an empty submenu as a leaf", "[launcher]") {
  const std::string json =
      R"({"items": [{"label": "A", "command": "true", "submenu": []}]})";
  auto items = parseLauncherMenu(json);
  REQUIRE(items.size() == 1);
  CHECK(items[0].label == "A");
  CHECK(items[0].submenu.empty());
}

TEST_CASE("Launcher menu skips broken entries but keeps the rest", "[launcher]") {
  const std::string json = R"({
    "items": [
      {"command": "no label here"},
      "not-an-object",
      {"label": "Good", "command": "echo hi"},
      {"label": "BadSubmenu", "submenu": "oops"}
    ]
  })";
  auto items = parseLauncherMenu(json);

  REQUIRE(items.size() == 2);
  CHECK(items[0].label == "Good");
  CHECK(items[0].command == "echo hi");
  CHECK(items[1].label == "BadSubmenu");
  CHECK(items[1].submenu.empty());
}

TEST_CASE("Launcher menu rejects invalid structure", "[launcher]") {
  CHECK_THROWS(parseLauncherMenu("not json at all"));
  CHECK_THROWS(parseLauncherMenu(R"({"noItems": []})"));
  CHECK_THROWS(parseLauncherMenu(R"({"items": "nope"})"));
  CHECK_THROWS(parseLauncherMenu(R"({"items": []})"));
  // Every entry broken -> nothing left -> error, so the module keeps its old menu.
  CHECK_THROWS(parseLauncherMenu(R"({"items": ["x", 5, null]})"));
}

TEST_CASE("buildMenuTree adds a menu item per leaf", "[launcher][menu]") {
  gtk_init(nullptr, nullptr);
  GtkWidget* menu = gtk_menu_new();

  std::vector<LauncherItem> items = {
      {.label = "Terminal", .command = "kitty"},
      {.label = "Files", .command = "nautilus"},
  };
  buildMenuTree(menu, items);

  GList* children = gtk_container_get_children(GTK_CONTAINER(menu));
  CHECK(g_list_length(children) == 2);
  CHECK(std::string(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(children, 0)))) ==
        "Terminal");
  CHECK(std::string(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(children, 1)))) == "Files");
  g_list_free(children);
  g_object_ref_sink(menu);  // sink then unref for a clean teardown
  g_object_unref(menu);
}

TEST_CASE("buildMenuTree adds a separator", "[launcher][menu]") {
  gtk_init(nullptr, nullptr);
  GtkWidget* menu = gtk_menu_new();

  std::vector<LauncherItem> items = {
      {.label = "A", .command = "true"},
      {.separator = true},
      {.label = "B", .command = "true"},
  };
  buildMenuTree(menu, items);

  GList* children = gtk_container_get_children(GTK_CONTAINER(menu));
  REQUIRE(g_list_length(children) == 3);
  CHECK(GTK_IS_SEPARATOR_MENU_ITEM(g_list_nth_data(children, 1)));
  g_list_free(children);
  g_object_ref_sink(menu);
  g_object_unref(menu);
}

TEST_CASE("buildMenuTree attaches a submenu", "[launcher][menu]") {
  gtk_init(nullptr, nullptr);
  GtkWidget* menu = gtk_menu_new();

  std::vector<LauncherItem> items = {
      {.label = "System", .submenu = {{.label = "Lock", .command = "swaylock"}}},
  };
  buildMenuTree(menu, items);

  GList* children = gtk_container_get_children(GTK_CONTAINER(menu));
  REQUIRE(g_list_length(children) == 1);
  GtkWidget* mi = GTK_WIDGET(g_list_nth_data(children, 0));
  REQUIRE(gtk_menu_item_get_submenu(GTK_MENU_ITEM(mi)) != nullptr);
  g_list_free(children);
  g_object_ref_sink(menu);
  g_object_unref(menu);
}

TEST_CASE("right-click-menu wrap: empty array is rejected (no empty menu)", "[launcher][rcm]") {
  Json::Value wrapped(Json::objectValue);
  wrapped["items"] = Json::Value(Json::arrayValue);  // mimic buildRightClickMenu's wrap
  CHECK_THROWS(parseLauncherMenu(wrapped.toStyledString()));
}

TEST_CASE("right-click-menu wrap: missing key yields no array", "[launcher][rcm]") {
  // buildRightClickMenu guards isArray() before wrapping; a non-array (missing
  // key reads null) means "not configured", not an error.
  Json::Value notConfigured;  // null
  CHECK_FALSE(notConfigured.isArray());  // the guard buildRightClickMenu relies on
}

TEST_CASE("right-click-menu wrap: invalid entry skipped, rest kept", "[launcher][rcm]") {
  Json::Value items(Json::arrayValue);
  Json::Value bad(Json::objectValue);
  bad["command"] = "no label";  // skipped: no label
  Json::Value good(Json::objectValue);
  good["label"] = "OK";
  good["command"] = "true";
  items.append(bad);
  items.append(good);
  Json::Value wrapped(Json::objectValue);
  wrapped["items"] = items;
  auto parsed = parseLauncherMenu(wrapped.toStyledString());
  REQUIRE(parsed.size() == 1);
  CHECK(parsed[0].label == "OK");
}
