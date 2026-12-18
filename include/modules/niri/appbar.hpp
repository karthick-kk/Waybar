#pragma once

#include <gtkmm/box.h>
#include <json/value.h>

#include <string>
#include <vector>

#include "AModule.hpp"
#include "bar.hpp"
#include "modules/niri/backend.hpp"

namespace waybar::modules::niri {

// Dash-to-panel-style task bar: one monochrome icon per app (consolidated
// across all workspaces/outputs) plus pinned favourites. Running apps show
// a split dash beneath the icon. Left-click focuses/launches, middle-click
// closes, scroll cycles through instances.
class AppBar : public AModule, public EventHandler {
 public:
  AppBar(const std::string& id, const Bar& bar, const Json::Value& config);
  ~AppBar() override;
  void update() override;

 private:
  struct AppEntry {
    std::string app_id;
    bool running{false};
    bool focused{false};
    unsigned instances{0};
    unsigned last_window_id{0};
  };

  void onEvent(const Json::Value& ev) override;
  void rebuild(const std::vector<AppEntry>& apps);
  std::vector<AppEntry> collect() const;
  static std::string signatureOf(const std::vector<AppEntry>& apps);
  static std::string launchCommandFor(const std::string& app_id);

  Gtk::Box box_;
  unsigned icon_size_{16};
  std::vector<std::string> favourites_;
  std::string last_signature_;
};

}  // namespace waybar::modules::niri
