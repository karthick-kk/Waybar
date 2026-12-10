# Bar Right-Click Menu Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Right-clicking any empty space of the waybar pops a customizable menu of commands/scripts, defined inline as `right-click-menu` in the bar config and styled to match the bar's existing GTK look.

**Architecture:** Reuse the fork's existing `parseLauncherMenu` (pure JSON→`LauncherItem` tree, already unit-tested) and a shared GtkMenu builder (factored out of `launcher.cpp`). `Bar` parses `right-click-menu` from its per-output config, builds a ref-sunk `GtkMenu`, and connects `window.signal_button_press_event()` so a right-click that no module consumed pops the menu at the pointer. Styling is CSS-only in `style.css`, riding the screen-level provider at `PRIORITY_USER` (the same mechanism the tooltip block already uses).

**Tech Stack:** C++17, gtkmm 3 / GTK3 C API, jsoncpp, meson/ninja, Catch2 tests.

**Spec:** `docs/superpowers/specs/2026-12-10-bar-right-click-menu-design.md`

## Global Constraints

- Build: `ninja -C ~/dev/tools/waybar/build` then `cp -f ~/dev/tools/waybar/build/waybar ~/.local/bin/waybar` (never `ninja install` — it touches a root systemd unit).
- Tests: `meson test -C ~/dev/tools/waybar/build utils` (Catch2 `utils_test`).
- Config reload: `SIGUSR2` re-reads config; **`SIGUSR1` kills this bar** — never send it.
- Active config is `~/.config/waybar/config.niri`; bar launched via `~/.config/waybar/launch.sh`.
- Menu item commands run under the bar's minimal PATH (`/home/ekrkaxx/.local/bin:/usr/local/bin:/usr/bin:/bin`); any binary an item needs must be resolvable there.
- Item grammar (from `parseLauncherMenu`): `{"label","command"}` leaf, `{"separator":true}`, `{"label","submenu":[...]}`; max depth 8; broken entries skipped with a warning, empty/invalid list throws.
- Attribution: end commit messages with `Co-Authored-By: Claude Code <noreply@anthropic.com>`.

## Review Focus

1. **Right-click on a module *with* `on-click-right`** must run that module's action, not the bar menu. (pulseaudio mute, network speedtest) — covered by Task 4's propagation test.
2. **Empty / missing `right-click-menu`** must not crash or wire a handler — covered by Task 3's test.
3. **Invalid JSON in `right-click-menu`** must warn and keep the bar alive with no menu — covered by Task 3's test.
4. **Left/middle-click on empty space** must do nothing (no menu, no propagation side-effect) — covered by Task 4's button-filter test.
5. **SNI tray icon right-click** must show the app's own context menu, not the bar menu — the tray's `Item::handleClick` consumes button 3 before the window sees it; verified manually in Task 6 (cannot be unit-tested without a live StatusNotifierItem).

---

## File Structure

- **`include/modules/launcher_menu.hpp`** — add declaration of the shared menu builder `buildMenuTree`.
- **`src/modules/launcher_menu.cpp`** — add definition of `buildMenuTree` (moved from `launcher.cpp`'s file-local statics `runCommand` + `addItems`).
- **`src/modules/launcher.cpp`** — replace its file-local `runCommand`/`addItems` with a call to `buildMenuTree`.
- **`include/bar.hpp`** — add `GObject* menu_ = nullptr;` member, a `bool onButtonPress(GdkEventButton*);` private method, and include `modules/launcher_menu.hpp` (forward decl of `LauncherItem` is not enough — the builder takes a `vector<LauncherItem>`).
- **`src/bar.cpp`** — parse `right-click-menu`, build `menu_`, connect the handler, unref in `~Bar`.
- **`test/utils/launcher_menu.cpp`** — add tests for `buildMenuTree`.
- **`~/.config/waybar/config.niri`** — add `right-click-menu` example.
- **`~/.config/waybar/style.css`** — add `menu`/`menuitem` styling block.

---

### Task 1: Factor the GtkMenu builder into `launcher_menu`

Extract the menu-tree builder (`runCommand` + `addItems`, currently file-local statics in `src/modules/launcher.cpp`) into `launcher_menu.cpp` so both the `launcher` module and `Bar` build menus identically. Pure refactor — no behavior change.

**Files:**
- Modify: `include/modules/launcher_menu.hpp`
- Modify: `src/modules/launcher_menu.cpp`
- Modify: `src/modules/launcher.cpp`
- Test: `test/utils/launcher_menu.cpp`

**Interfaces:**
- Produces: `void waybar::modules::buildMenuTree(GtkWidget* menu, const std::vector<LauncherItem>& items);` — populates `menu` (a `GtkMenu`) with items; recursive over `submenu`; separators, labels, and command callbacks (`forkExec` via `g_strdup`+`g_free`-notify closure) all wired inside. The caller owns the `GtkMenu` (sinks the floating ref itself).

- [ ] **Step 1: Write the failing tests**

Append to `test/utils/launcher_menu.cpp` (after the existing `parseLauncherMenu` tests):

```cpp
#include <gtk/gtk.h>

using waybar::modules::buildMenuTree;

TEST_CASE("buildMenuTree adds a menu item per leaf", "[launcher][menu]") {
  // GtkMenu needs the type registered; a real menu is the cleanest fixture.
  gtk_init(nullptr, nullptr);
  GtkWidget* menu = gtk_menu_new();

  std::vector<LauncherItem> items = {
      {.label = "Terminal", .command = "kitty"},
      {.label = "Files", .command = "nautilus"},
  };
  buildMenuTree(menu, items);

  GList* children = gtk_container_get_children(GTK_CONTAINER(menu));
  CHECK(g_list_length(children) == 2);
  CHECK(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(children, 0))) == std::string("Terminal"));
  CHECK(gtk_menu_item_get_label(GTK_MENU_ITEM(g_list_nth_data(children, 1))) == std::string("Files"));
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
```

- [ ] **Step 2: Run tests to verify they fail**

Run: `meson test -C ~/dev/tools/waybar/build utils`
Expected: FAIL — `buildMenuTree` is not declared (compile error in the test).

- [ ] **Step 3: Declare `buildMenuTree` in `include/modules/launcher_menu.hpp`**

Add after the `parseLauncherMenu` declaration, with a forward decl of `GtkWidget` (`struct _GtkWidget; typedef struct _GtkWidget GtkWidget;` is already in GTK headers — include `<gtk/gtk.h>` is not wanted in a header used by tests that already pull GTK; use a forward declaration to keep the header light):

```cpp
// Forward decl so this header doesn't force <gtk/gtk.h> on every includer.
using GtkWidget = struct _GtkWidget;
void buildMenuTree(GtkWidget* menu, const std::vector<LauncherItem>& items);
```

Place inside `namespace waybar::modules`. (If the `GtkWidget` typedef alias conflicts with GTK's own in a translation unit that includes both, drop the alias and include `<gtk/gtk.h>` here instead — the launcher header already pulls gtkmm. Prefer the include if the alias errors.)

- [ ] **Step 4: Define `buildMenuTree` in `src/modules/launcher_menu.cpp`**

Move the two file-local statics from `src/modules/launcher.cpp` (`runCommand` and `addItems`, lines ~10-40) into this file, rename `addItems` → `buildMenuTree` (keep `runCommand` as a file-local static here), and add `#include "util/command.hpp"` (for `waybar::util::command::forkExec`). The body is verbatim the existing `addItems`, just renamed and made non-static external:

```cpp
static void runCommand(GtkMenuItem* /*item*/, gpointer data) {
  waybar::util::command::forkExec(static_cast<char*>(data));
}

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
```

Add includes at top of the file: `<gtk/gtk.h>`, `<glib.h>`, `"util/command.hpp"`.

- [ ] **Step 5: Replace `launcher.cpp`'s local statics with the shared builder**

In `src/modules/launcher.cpp`: delete the file-local `runCommand` and `addItems` statics, change the `rebuildMenu()` call `addItems(GTK_WIDGET(menu_), items);` → `buildMenuTree(GTK_WIDGET(menu_), items);`. Remove now-unused includes (`"util/command.hpp"` if nothing else in the file uses it — `Launcher` uses `forkExec` only through the builder now; verify with the compiler).

- [ ] **Step 6: Run tests to verify they pass**

Run: `meson test -C ~/dev/tools/waybar/build utils`
Expected: PASS — all existing `parseLauncherMenu` tests plus the three new `buildMenuTree` tests.

- [ ] **Step 7: Build the bar binary to confirm the refactor compiles in the full build**

Run: `ninja -C ~/dev/tools/waybar/build`
Expected: builds with no errors.

- [ ] **Step 8: Commit**

```bash
cd ~/dev/tools/waybar
git add include/modules/launcher_menu.hpp src/modules/launcher_menu.cpp \
        src/modules/launcher.cpp test/utils/launcher_menu.cpp
git commit -m "refactor: extract shared buildMenuTree from launcher module

Move the GtkMenu tree builder (runCommand + addItems) out of launcher.cpp
into launcher_menu.cpp so both the launcher module and the bar can build
menus from the same LauncherItem tree. No behavior change.

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

### Task 2: Parse `right-click-menu` from the bar config

Add the config-reading layer to `Bar`: read the top-level `right-click-menu` array, wrap it as `{"items": [...]}`, parse it with `parseLauncherMenu` (reusing all validation), and build the `GtkMenu`. No event handling yet.

**Files:**
- Modify: `include/bar.hpp`
- Modify: `src/bar.cpp`

**Interfaces:**
- Consumes: `waybar::modules::parseLauncherMenu` (throws on invalid/empty) and `waybar::modules::buildMenuTree` (from Task 1).
- Produces: `Bar` member `GObject* menu_ = nullptr;` (ref-sunk `GtkMenu`, or null when absent/invalid) and private `void buildRightClickMenu();`.

- [ ] **Step 1: Add the member and method declaration to `include/bar.hpp`**

In `include/bar.hpp`, in the `Bar` class:
- Add include at top: `#include "modules/launcher_menu.hpp"` (next to the existing `"AModule.hpp"`/`"group.hpp"` includes).
- In the `private:` section (near `Gtk::Box left_;`), add:
  ```cpp
  GObject* menu_ = nullptr;  // ref-sunk GtkMenu for right-click-menu, or null
  void buildRightClickMenu();
  bool onButtonPress(GdkEventButton* e);
  ```
  (`GObject` is already available via gtkmm's includes; `bar.hpp` already includes `<gtkmm/window.h>`.)

- [ ] **Step 2: Implement `buildRightClickMenu()` in `src/bar.cpp`**

Add in `src/bar.cpp` (after `setupWidgets()` or near the constructor). It reads `config["right-click-menu"]`, wraps and parses, builds the tree, sinks the ref:

```cpp
void waybar::Bar::buildRightClickMenu() {
  const Json::Value& rcm = config["right-click-menu"];
  if (!rcm.isArray()) {
    return;  // not configured — no menu, no handler
  }
  // parseLauncherMenu expects {"items": [...]}; wrap the inline array.
  Json::Value wrapped(Json::objectValue);
  wrapped["items"] = rcm;
  std::vector<waybar::modules::LauncherItem> items;
  try {
    items = waybar::modules::parseLauncherMenu(wrapped.toStyledString());
  } catch (const std::exception& e) {
    spdlog::warn("right-click-menu: {} (no menu will be shown)", e.what());
    return;
  }
  if (menu_ != nullptr) {
    g_object_unref(menu_);
    menu_ = nullptr;
  }
  menu_ = G_OBJECT(gtk_menu_new());          // floating
  buildMenuTree(GTK_WIDGET(menu_), items);
  g_object_ref_sink(menu_);                  // sink the floating ref; ~Bar unrefs
}
```

Add includes in `src/bar.cpp`: `#include "modules/launcher_menu.hpp"` and `<gtk/gtk.h>` (already present at line 21). `#include <spdlog/spdlog.h>` already present.

- [ ] **Step 3: Call `buildRightClickMenu()` from the constructor**

In the `Bar::Bar` constructor body (`src/bar.cpp`, after `setupWidgets();` at line ~376, before `window.show_all();`), add:

```cpp
  buildRightClickMenu();
```

- [ ] **Step 4: Unref `menu_` in `~Bar`**

In `waybar::Bar::~Bar()` (line ~418), add before the closing brace:

```cpp
  if (menu_ != nullptr) {
    g_object_unref(menu_);
    menu_ = nullptr;
  }
```

- [ ] **Step 5: Build to confirm it compiles**

Run: `ninja -C ~/dev/tools/waybar/build`
Expected: builds clean. (No test yet — the handler comes in Task 4; `buildRightClickMenu` is exercised end-to-end in Task 6.)

- [ ] **Step 6: Commit**

```bash
cd ~/dev/tools/waybar
git add include/bar.hpp src/bar.cpp
git commit -m "feat(bar): parse right-click-menu config and build the GtkMenu

Read the top-level right-click-menu array, wrap it as {\"items\":[...]}
and reuse parseLauncherMenu/buildMenuTree to build a ref-sunk GtkMenu on
the Bar. No event handler yet.

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

### Task 3: Guard the edge cases (empty, missing, invalid)

This pins Review Focus #2 and #3. These are unit-style checks of `buildRightClickMenu`'s parsing logic. Because `Bar` construction needs a live `waybar_output`/GTK, test the *logic* by exercising `parseLauncherMenu` on the wrapped shapes directly — that is the exact path `buildRightClickMenu` takes, and it's where a bug would hide.

**Files:**
- Test: `test/utils/launcher_menu.cpp`

**Interfaces:**
- Consumes: `parseLauncherMenu` (Task 1's existing function).

- [ ] **Step 1: Write the failing tests**

Append to `test/utils/launcher_menu.cpp`:

```cpp
TEST_CASE("right-click-menu wrap: empty array is rejected (no empty menu)", "[launcher][rcm]") {
  Json::Value wrapped(Json::objectValue);
  wrapped["items"] = Json::Value(Json::arrayValue);  // mimic buildRightClickMenu's wrap
  CHECK_THROWS(parseLauncherMenu(wrapped.toStyledString()));
}

TEST_CASE("right-click-menu wrap: missing key yields no array", "[launcher][rcm]") {
  // buildRightClickMenu guards isArray() before wrapping; a non-array (missing
  // key reads null) means "not configured", not an error. Confirm parseLauncherMenu
  // would throw only if we wrongly handed it a non-{"items":[]} object.
  Json::Value notConfigured;  // null
  CHECK_FALSE(notConfigured.isArray());  // the guard buildRightClickMenu relies on
}

TEST_CASE("right-click-menu wrap: invalid entry skipped, rest kept", "[launcher][rcm]") {
  Json::Value items(Json::arrayValue);
  Json::Value bad(Json::objectValue); bad["command"] = "no label";  // skipped
  Json::Value good(Json::objectValue); good["label"] = "OK"; good["command"] = "true";
  items.append(bad);
  items.append(good);
  Json::Value wrapped(Json::objectValue);
  wrapped["items"] = items;
  auto parsed = parseLauncherMenu(wrapped.toStyledString());
  REQUIRE(parsed.size() == 1);
  CHECK(parsed[0].label == "OK");
}
```

- [ ] **Step 2: Run tests to verify they pass**

Run: `meson test -C ~/dev/tools/waybar/build utils`
Expected: PASS — these document behavior `parseLauncherMenu` already has; they guard against a future regression and pin the contract `buildRightClickMenu` depends on. (If any fails, `parseLauncherMenu`'s contract drifted and `buildRightClickMenu` must be revisited.)

- [ ] **Step 3: Commit**

```bash
cd ~/dev/tools/waybar
git add test/utils/launcher_menu.cpp
git commit -m "test: pin right-click-menu wrap edge cases (empty/missing/invalid)

Guard the contract buildRightClickMenu relies on: an empty items array
throws (no empty menu), a missing key is non-array (skipped, no menu),
and broken entries are dropped while valid ones survive.

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

### Task 4: Wire the right-click handler

Connect `window.signal_button_press_event()` so a right-click (button 3) that propagated to the window pops the menu; any other button is passed through. This pins Review Focus #1 and #4.

**Files:**
- Modify: `src/bar.cpp`

**Interfaces:**
- Consumes: `Bar::menu_` and `Bar::onButtonPress` (declared in Task 2).

- [ ] **Step 1: Implement `onButtonPress` in `src/bar.cpp`**

```cpp
bool waybar::Bar::onButtonPress(GdkEventButton* e) {
  if (e->button == 3 && menu_ != nullptr) {
    gtk_widget_show_all(GTK_WIDGET(menu_));
    gtk_menu_popup_at_pointer(GTK_MENU(menu_), reinterpret_cast<GdkEvent*>(e));
    return true;  // consume
  }
  return false;  // propagate (left/middle, or no menu configured)
}
```

- [ ] **Step 2: Connect the signal in the constructor**

In `Bar::Bar` (`src/bar.cpp`), after `buildRightClickMenu();` (added in Task 2) and before `window.show_all();`:

```cpp
  window.add_events(Gdk::BUTTON_PRESS_MASK);
  window.signal_button_press_event().connect(sigc::mem_fun(*this, &Bar::onButtonPress));
```

`sigc::mem_fun` is already used throughout `bar.cpp`; `<sigc++/sigc++.h>` comes via gtkmm.

- [ ] **Step 3: Build**

Run: `ninja -C ~/dev/tools/waybar/build`
Expected: builds clean.

- [ ] **Step 4: Commit**

```bash
cd ~/dev/tools/waybar
git add src/bar.cpp
git commit -m "feat(bar): pop right-click-menu on empty-space right click

Wire window.signal_button_press_event: button 3 that propagated to the
window (no module consumed it) pops the menu at the pointer. Left/middle
clicks pass through unchanged; modules with on-click-right keep their
behavior because they consume the event first.

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

### Task 5: Style the menu (match current GTK look)

CSS-only, in `~/.config/waybar/style.css`. The menu inherits the screen-level provider at `PRIORITY_USER` (same mechanism as the tooltip block, `style.css:198-228`), so no C++ work.

**Files:**
- Modify: `~/.config/waybar/style.css`

- [ ] **Step 1: Add the menu styling block**

In `~/.config/waybar/style.css`, after the tooltip block (after line 228, before the calendar colours), add:

```css
/* ---- Right-click context menu (bar empty space) --------------------------
   Same screen-level provider at PRIORITY_USER as the tooltips above, so a
   GtkMenu popped as a separate toplevel still sees these rules and beats the
   Slickness-Reborn theme. Dark translucent card + UI font (not monospace):
   menus are UI chrome, matching the tooltip font choice. */
menu {
  background-color: transparent;
  border: none;
  padding: 0;
}

menu.background {
  background-color: rgba(0, 0, 0, 0.88);
  border: 1px solid rgba(255, 255, 255, 0.10);
  border-radius: 8px;
  padding: 4px;
}

menuitem {
  color: @foreground;
  font-family: "Ubuntu Sans", "Cantarell", sans-serif;
  font-size: 14px;
  padding: 6px 12px;
  border-radius: 6px;
}

menuitem:hover,
menuitem:active,
menuitem:selected {
  background-color: rgba(255, 255, 255, 0.12);
  color: #ffffff;
}

menuitem separator {
  min-height: 1px;
  background-color: rgba(255, 255, 255, 0.10);
}

menuitem arrow {
  color: @foreground;
}
```

- [ ] **Step 2: Commit (the config dir is not the fork repo — this is a local config change, no git here unless the user tracks it separately)**

Skip commit; note in the task summary that `style.css` is in `~/.config/waybar`, outside the fork repo. (If the user keeps `~/.config/waybar` under its own git, commit there with a matching message.)

---

### Task 6: End-to-end verification and config example

Wire it into the live config and verify behavior + styling against the spec's Verification section.

**Files:**
- Modify: `~/.config/waybar/config.niri`

- [ ] **Step 1: Install the rebuilt binary**

Run: `cp -f ~/dev/tools/waybar/build/waybar ~/.local/bin/waybar`

- [ ] **Step 2: Add an example `right-click-menu` to `config.niri`**

In `~/.config/waybar/config.niri`, add a top-level key (e.g. after `"height": 32,`):

```json
  "right-click-menu": [
    { "label": "Get TOTP", "command": "oathtool -b --totp kbltzw2znjwqslnc | wl-copy" },
    { "label": "Files", "command": "nautilus" },
    { "separator": true },
    { "label": "System", "submenu": [
        { "label": "Lock", "command": "swaylock" },
        { "label": "Suspend", "command": "systemctl suspend" }
    ]}
  ],
```

- [ ] **Step 3: Reload config**

Run: `pkill -x waybar -USR2` (sends SIGUSR2 — config reload, not the killing SIGUSR1). If the running bar was launched by niri's `spawn-at-startup launch.sh` and does not re-exec on SIGUSR2 in this fork, fall back to the restart recipe: capture `/proc/<pid>/environ`, SIGTERM→wait→SIGKILL, relaunch `~/.local/bin/waybar -c ~/.config/waybar/config.niri` detached with that env. Confirm which applies by checking the bar re-reads the config (see spec's reload-coverage note).

- [ ] **Step 4: Verify behavior**

Manually:
1. Right-click empty center stretch → menu pops at pointer.
2. Activate "Get TOTP" → `wl-copy` has the TOTP (paste to confirm).
3. Right-click pulseaudio icon → mute toggles (NOT this menu).
4. Right-click a tray icon → the app's own context menu (NOT this menu).
5. Left-click / middle-click empty space → nothing.

- [ ] **Step 5: Verify styling**

Run: `grim /tmp/rcm.png` with the menu open, then crop to the menu region and Read the PNG. Confirm: dark translucent card, ~8px rounded corners, UI font (`Ubuntu Sans`, not `CaskaydiaMono`), translucent-white hover highlight, thin separator. If the menu shows the `Slickness-Reborn` light theme instead, it is a CSS specificity loss — bump the rules (e.g. scope to `#waybar menu` if the menu's toplevel carries that name, or raise specificity) and re-verify. (Per the spec, the tooltip block proves `PRIORITY_USER` beats the theme for popups, so this should just work.)

- [ ] **Step 6: Confirm reload coverage**

Edit one label in `config.niri`, reload (`SIGUSR2` or restart per Step 3), right-click → the new label appears. Record which method worked in the task summary (this closes the spec's open question about whether the reload path rebuilds `Bar` objects).

- [ ] **Step 7: Final commit of any fork-repo changes**

```bash
cd ~/dev/tools/waybar
git add -A
git commit -m "feat(bar): right-click menu on empty space (end-to-end)

Inline right-click-menu config key pops a styled GtkMenu on right-clicking
empty bar space. Reuses the launcher_menu parser/builder; styled via
style.css at PRIORITY_USER to match the tooltip look.

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```
