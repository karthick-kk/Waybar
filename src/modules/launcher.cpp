#include "modules/launcher.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "config.hpp"
#include "util/command.hpp"

namespace fs = std::filesystem;

namespace waybar::modules {

Launcher::Launcher(const std::string& id, const Json::Value& config)
    : ALabel(config, "launcher", id, "☰", 0, false, true) {
  if (!config_["config-file"].isString()) {
    throw std::runtime_error("launcher: missing required 'config-file' option");
  }
  auto expanded = Config::tryExpandPath(config_["config-file"].asString(), "");
  if (expanded.empty()) {
    throw std::runtime_error("launcher: config-file not found: " +
                             config_["config-file"].asString());
  }
  cfgPath_ = expanded.front();
  cfgFile_ = Gio::File::create_for_path(cfgPath_);

  // Which button opens the menu: "left"/"middle"/"right" or 1/2/3 (default left).
  if (config_["menu-button"].isUInt()) {
    menuButton_ = std::clamp(config_["menu-button"].asUInt(), 1u, 3u);
  } else if (config_["menu-button"].isString()) {
    const std::string btn = config_["menu-button"].asString();
    menuButton_ = btn == "middle" ? 2u : (btn == "right" ? 3u : 1u);
  }

  setLabelMarkup(format_);  // static label; honor the `format` option if present

  rebuildMenu();
  if (menu_ == nullptr) {
    spdlog::warn("launcher: could not build menu from {}; menu stays empty until it is valid",
                 cfgPath_);
  }

  // Watch the config file's parent *directory*, not the file: editors save
  // atomically (write to a temp file, then rename over), which a file monitor
  // would never see.
  if (cfgFile_) {
    if (auto parent = cfgFile_->get_parent()) {
      monitor_ = parent->monitor_directory();
      if (monitor_) {
        monitor_->signal_changed().connect(
            [this](const Glib::RefPtr<Gio::File>& changed, const Glib::RefPtr<Gio::File>& other,
                   Gio::FileMonitorEvent event) {
              onFileChanged(changed, other, event);
            });
      } else {
        spdlog::warn("launcher: monitor_directory() returned null");
      }
    }
  }
}

Launcher::~Launcher() {
  if (reloadTimer_.connected()) {
    reloadTimer_.disconnect();
  }
  if (retryTimer_.connected()) {
    retryTimer_.disconnect();
  }
  monitor_.reset();
}

void Launcher::rebuildMenu() {
  std::ifstream in(cfgPath_);
  if (!in) {
    spdlog::warn("launcher: cannot read config {}", cfgPath_);
    return;
  }
  std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<LauncherItem> items;
  try {
    items = parseLauncherMenu(content);
  } catch (const std::exception& e) {
    spdlog::warn("launcher: keeping last good menu ({}: {})", cfgPath_, e.what());
    return;
  }

  // AModule's destructor only unrefs menu_; it cannot be re-parented, so the old
  // one must be unref'd (destroying its children) before the new one is installed.
  if (menu_ != nullptr) {
    g_object_unref(menu_);
    menu_ = nullptr;
  }
  menu_ = G_OBJECT(gtk_menu_new());  // floating
  buildMenuTree(GTK_WIDGET(menu_), items);
  g_object_ref(menu_);  // sinks the floating ref; AModule::~AModule unrefs it
}

bool Launcher::handleToggle(GdkEventButton* const& e) {
  if (e->button == menuButton_ && menu_ != nullptr) {
    gtk_widget_show_all(GTK_WIDGET(menu_));
    gtk_menu_popup_at_pointer(GTK_MENU(menu_), reinterpret_cast<GdkEvent*>(e));
    if (auto* child = event_box_.get_child(); child != nullptr) {
      child->unset_state_flags(Gtk::StateFlags::STATE_FLAG_PRELIGHT);
    }
    return true;  // consume; the menu-opening click does not also run on-click
  }
  return ALabel::handleToggle(e);
}

void Launcher::onFileChanged(const Glib::RefPtr<Gio::File>& changed,
                             const Glib::RefPtr<Gio::File>& other, Gio::FileMonitorEvent event) {
  if (!cfgFile_) {
    return;
  }
  const bool ours = (changed && changed->equal(cfgFile_)) || (other && other->equal(cfgFile_));
  const bool interesting = event == Gio::FileMonitorEvent::FILE_MONITOR_EVENT_CHANGED ||
                           event == Gio::FileMonitorEvent::FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
                           event == Gio::FileMonitorEvent::FILE_MONITOR_EVENT_CREATED ||
                           event == Gio::FileMonitorEvent::FILE_MONITOR_EVENT_DELETED;
  if (!ours || !interesting) {
    return;
  }
  if (reloadPending_) {
    return;  // already scheduled (debounced)
  }
  reloadPending_ = true;
  reloadTimer_ = Glib::signal_timeout().connect(
      [this]() {
        reloadPending_ = false;
        if (retryTimer_.connected()) {
          retryTimer_.disconnect();
        }
        rebuildMenu();
        dp.emit();
        if (menu_ == nullptr && !fs::exists(cfgPath_)) {
          // Config was deleted (or mid-rename): retry shortly in case the editor
          // is about to write it back.
          spdlog::warn("launcher: config {} not found, retrying in 2 s", cfgPath_);
          retryTimer_ = Glib::signal_timeout().connect_seconds(
              [this]() {
                retryTimer_ = {};
                if (fs::exists(cfgPath_)) {
                  rebuildMenu();
                  dp.emit();
                }
                return false;
              },
              2);
        }
        return false;
      },
      100);  // 100 ms debounce coalesces bursts of file events into one rebuild
}

}  // namespace waybar::modules
