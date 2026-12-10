# Bar right-click menu (empty space) — design

Date: 2026-12-10
Repo: `~/dev/tools/waybar` (personal fork, meson/ninja, installed to `~/.local/bin/waybar`)

## Intent

Right-clicking any empty space of the waybar pops a customizable menu of
actions (commands/scripts), defined inline in the waybar config. The user
wants one obvious "menu surface" on the bar that doesn't depend on which
module they hover, and wants to edit the item list in the config file
itself.

## Approach chosen

**Inline `right-click-menu` list at the top level of the bar config**,
wired by a small handler on the bar window.

Alternatives considered and rejected:

- **File-based menu** (`"menu-file": "launcher.json"`): the fork already has
  a full `launcher` module with this schema, a GtkMenu builder, and hot
  reload. Rejected by user choice — the list should live in the waybar
  config, one file.
- **New dedicated module instance** (e.g. a zero-width `custom` at the end
  of `modules-right`): no, because it only covers its own tiny area, not
  the empty space.

### Why the window handler works

`AModule::handleUserEvent` returns `false` for a button/event combination
the module has no action for, so right-clicks on modules *without*
`on-click-right` propagate up through the box to the toplevel window.
`BarWindow` (a plain `Gtk::Window` in `src/bar.cpp`) currently has no
button handler, so a window-level `button-press-event` connection sees:

- right-clicks on truly empty space (the center stretch, gaps), and
- right-clicks on modules that don't define one (cpu, memory, temperature,
  battery, most custom modules, the soundbar).

Modules that *do* define `on-click-right` (pulseaudio mute, network
speedtest, clock calendar) and SNI tray icons (their own app context menu)
consume the event first and are untouched — intended behavior.

## Config schema

```json
"right-click-menu": [
  { "label": "Get TOTP", "command": "oathtool -b --totp ... | wl-copy" },
  { "separator": true },
  { "label": "System", "submenu": [ { "label": "Lock", "command": "swaylock" } ] }
]
```

Same item grammar the fork already parses (`launcher_menu.cpp`):
`label` + optional `command`, `{"separator": true}`, optional `submenu`
array, max depth 8, structurally broken entries skipped with a warning.

## Styling the menu (matches current GTK style)

The menu is a real `GtkMenu` — a separate toplevel popup, not a child of
`window#waybar`. Two facts make it inherit the bar's look:

1. `Client::setupCss` (`src/client.cpp:253`) adds the stylesheet via
   `add_provider_for_screen(default_screen, ..., PRIORITY_USER)` — screen-wide,
   so every toplevel the bar pops (tooltips today, this menu tomorrow) sees the
   same rules.
2. The existing tooltip block (`style.css:198-228`) already overrides the
   `Slickness-Reborn` theme for a popup to a near-black rounded card. The same
   mechanism applies to `menu` / `menuitem` nodes.

So no C++ styling work is needed; the match is done in `style.css`, mirroring
the tooltip block:

- `menu` / `menu.background` — `rgba(0,0,0,0.88)` bg, `1px solid
  rgba(255,255,255,0.10)` border, `8px` radius, transparent outer window (same
  two-node split as `tooltip` / `tooltip.background`).
- `menuitem` — `@foreground` text, `Ubuntu Sans`/`Cantarell` font (NOT the
  bar's monospace; menus are UI chrome, matching the tooltip font choice),
  `padding: 6px 12px`, `border-radius: 6px`.
- `menuitem:hover` / `:active` / `:selected` — accent or translucent-white
  highlight; `color: #fff`.
- `separator` — thin `rgba(255,255,255,0.10)` line, `min-height: 1px`.
- `menuitem arrow` (submenu chevron) — `@foreground` so it isn't the theme's
  default.

Place these next to the tooltip block in `style.css`, gated by a comment that
they ride the screen-level provider at `PRIORITY_USER`. Verify by screenshot
(`grim`); a wrong font/bg means a specificity loss to `Slickness-Reborn` — bump
specificity or scope to `#waybar menu` if so (the menu's toplevel may or may
not carry `#waybar`; test, don't assume).

## Implementation sketch

- `include/modules/launcher_menu.hpp` / `src/modules/launcher_menu.cpp`:
  - keep `parseLauncherMenu` (it requires `{"items": [...]}`); when the bar
    config carries `right-click-menu`, wrap the array in `{"items": ...}`
    before calling it, reusing all validation and warnings;
  - factor the `addItems(GtkMenu*)` tree builder (currently a file-local
    static in `launcher.cpp`) into this header/cpp as a shared function so
    the launcher module and the bar use the same builder, and the command
    callback (`forkExec` via GClosure with `g_free` notify) is defined once.
- `include/bar.hpp` + `src/bar.cpp`:
  - `Bar` parses `right-click-menu` from its (per-output) config in the
    constructor; if present and non-empty, builds `GtkWidget* menu_`
    (ref-sunk; destroyed in `~Bar`) and connects
    `window.signal_button_press_event()`.
  - Handler: if `e->button == 3` → `gtk_widget_show_all(menu_)` +
    `gtk_menu_popup_at_pointer(menu_, (GdkEvent*)e)` (same idiom as
    `Launcher::handleToggle`) and return `true` (consume). Any other button
    returns `false` (propagate, no behavior change).
  - If the key is present but empty/invalid: `spdlog::warn`, no handler
    wired.
- `style.css`: add the `menu`/`menuitem` block (above) next to the tooltip
  rules — this is what makes the menu match the current GTK style.
- Config example goes into `man/` only if the fork maintains docs there
  (it doesn't currently — skip).

## Reload behavior

- Edits to the list take effect on `SIGUSR2` (config reload) — expected,
  because the reload path rebuilds the bars; **verify during
  implementation** that the reload path really recreates `Bar` objects
  (upstream it does). If it only rebuilds modules, document that a bar
  restart is needed for this one key.
- No hot reload for the inline list (file watching) — that remains the
  `launcher` module's job if ever wanted.

## Goals / non-goals / anti-goals

Goals:
- Right-click on any empty bar area pops the menu at the pointer.
- Item list editable in the waybar config (per-session: `config.niri`,
  `config.sway`, ...).
- Zero change to existing module/tray click behavior.

Non-goals:
- No hot reload of the inline list, no per-module override, no
  left/middle-click variants (a `menu-button`-style option can come later
  if wanted), no keyboard invocation.

Anti-goals:
- Must not swallow right-clicks that a module/tray handles today.
- No bar *process* restart required for item edits (SIGUSR2 suffices, or
  the usual restart recipe if reload doesn't cover it).

## Constraints (from prior work on this box)

- Restart recipe (only if needed): capture live `/proc/<pid>/environ`,
  SIGTERM → wait → SIGKILL, relaunch `~/.local/bin/waybar` detached with
  that env (niri `spawn-at-startup "launch.sh"` does not auto-restart).
  `SIGUSR2` = config reload; **`SIGUSR1` kills the bar** — never send it.
- Build: `ninja -C build` then `cp -f build/waybar ~/.local/bin/waybar`
  (not `ninja install`).
- Bar launched via `~/.config/waybar/launch.sh` by niri; active config is
  `config.niri`.
- Menu item commands run under the bar's minimal PATH — any binary an item
  needs must be resolvable there (symlink into `~/.local/bin`, same rule
  as `bluelight.sh`).

## Verification

1. `ninja -C build` clean; `cp -f build/waybar ~/.local/bin/waybar`.
2. Add a small `right-click-menu` (2 items + separator + submenu) to
   `config.niri`; `SIGUSR2`.
3. Right-click the empty center stretch → menu pops at pointer; activate an
   item → command runs (use an observable command, e.g. `notify-send`).
4. Right-click pulseaudio icon → its mute behavior, not this menu.
5. Right-click a tray icon → the app's own context menu.
6. Left/middle click on empty space → nothing (unchanged).
7. Edit the list, `SIGUSR2` → new list appears (confirms reload coverage).
8. **Style check**: `grim /tmp/menu.png` with the menu open; crop + Read the
   PNG. Confirm dark translucent card, rounded corners, UI font (not
   monospace), accent on hover, thin separator — matching the tooltip look.
   If the menu shows the `Slickness-Reborn` theme instead, it's a CSS
   specificity loss (see Styling section).
9. Click verification: orca/computer-use on the center area, or manual;
   screenshots via `grim` (menus are layer surfaces, they capture).
