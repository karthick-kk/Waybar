#pragma once

#include <giomm/file.h>
#include <giomm/filemonitor.h>
#include <gtkmm/menu.h>

#include <string>

#include "ALabel.hpp"
#include "modules/launcher_menu.hpp"

namespace waybar::modules {

// A bar module that shows a button; clicking it (default: left click, see
// "menu-button") pops a dropdown menu whose items run bash commands via
// /bin/sh. The menu tree is loaded from the JSON file named by the
// "config-file" bar option and reloaded automatically when that file changes
// (atomic editor saves included), so the menu is editable at any time.
class Launcher : public ALabel {
 public:
  Launcher(const std::string& id, const Json::Value& config);
  ~Launcher() override;

 private:
  bool handleToggle(GdkEventButton* const& e) override;
  void rebuildMenu();
  void onFileChanged(const Glib::RefPtr<Gio::File>&, const Glib::RefPtr<Gio::File>&,
                     Gio::FileMonitorEvent);

  std::string cfgPath_;
  uint menuButton_ = 1;
  Glib::RefPtr<Gio::File> cfgFile_;
  Glib::RefPtr<Gio::FileMonitor> monitor_;  // watches the config file's parent dir
  bool reloadPending_ = false;
  sigc::connection reloadTimer_;
  sigc::connection retryTimer_;
};

}  // namespace waybar::modules
