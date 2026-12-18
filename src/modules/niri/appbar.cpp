#include "modules/niri/appbar.hpp"

#include <glibmm/spawn.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/image.h>
#include <gtkmm/label.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <unordered_map>

#include "util/icon_loader.hpp"

namespace waybar::modules::niri {

namespace {

// Monochrome tint for icons and dashes (the bar's @foreground, #cdd6f4).
constexpr double kR = 205.0 / 255, kG = 214.0 / 255, kB = 244.0 / 255;

// Recolor a pixbuf to a single color via luminance→alpha.
Glib::RefPtr<Gdk::Pixbuf> recolor(const Glib::RefPtr<Gdk::Pixbuf>& src) {
  if (!src) return {};
  const int w = src->get_width(), h = src->get_height();
  const int nch = src->get_n_channels(), row = src->get_rowstride();
  const bool has_alpha = src->get_has_alpha();
  const guchar* sp = src->get_pixels();

  auto out = Gdk::Pixbuf::create(Gdk::COLORSPACE_RGB, true, 8, w, h);
  if (!out) return {};
  const int orow = out->get_rowstride(), onch = out->get_n_channels();
  guchar* op = out->get_pixels();

  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const guchar* c = sp + (size_t)y * row + (size_t)x * nch;
      guchar* o = op + (size_t)y * orow + (size_t)x * onch;
      double a = (has_alpha ? c[3] / 255.0 : 1.0) *
                 (0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]) / 255.0;
      o[0] = 205; o[1] = 214; o[2] = 244;
      o[3] = static_cast<guchar>(a * 255.0);
    }
  }
  return out;
}

// Load an app's icon from the theme and recolor it monochrome.
bool loadIcon(Gtk::Image& image, const Glib::RefPtr<Gio::DesktopAppInfo>& info, int size) {
  if (!info) return false;
  auto theme = Gtk::IconTheme::get_default();
  std::string name;
  auto wm = info->get_startup_wm_class();
  if (!wm.empty() && theme->lookup_icon(wm, size)) name = wm;
  else if (info->get_icon()) name = info->get_icon()->to_string();
  if (name.empty()) return false;

  Glib::RefPtr<Gdk::Pixbuf> pb;
  try { pb = theme->load_icon(name, size, Gtk::ICON_LOOKUP_FORCE_SIZE); }
  catch (...) { return false; }
  if (!pb) return false;

  auto mono = recolor(pb);
  if (!mono) return false;
  image.set(mono);
  return true;
}

// Send a niri IPC action to focus/close a window by id.
void sendAction(const char* action, unsigned id) {
  try {
    Json::Value req(Json::objectValue);
    auto& a = (req["Action"] = Json::Value(Json::objectValue));
    auto& act = (a[action] = Json::Value(Json::objectValue));
    act["id"] = id;
    IPC::send(req);
  } catch (const std::exception& e) {
    spdlog::error("AppBar: {} {} failed: {}", action, id, e.what());
  }
}

}  // namespace

// Running indicator: a full-width bar under the icon, split into N segments.
class DashBar : public Gtk::DrawingArea {
 public:
  DashBar(int instances, int width, bool active)
      : instances_(std::max(1, instances)), active_(active) {
    set_size_request(width, kHeight);
    set_halign(Gtk::ALIGN_FILL);
  }

 private:
  static constexpr int kHeight = 4;
  static constexpr double kGap = 2.0;

  bool on_draw(const Cairo::RefPtr<Cairo::Context>& cr) override {
    const int n = instances_;
    const double w = get_allocated_width();
    const double seg = (w - (n - 1) * kGap) / n;
    const double cy = get_allocated_height() / 2.0;
    cr->set_source_rgba(kR, kG, kB, active_ ? 1.0 : 0.65);
    for (int i = 0; i < n; ++i) {
      cr->rectangle(i * (seg + kGap), cy - 1.0, seg, 2.0);
      cr->fill();
    }
    return true;
  }

  int instances_;
  bool active_;
};

AppBar::AppBar(const std::string& id, const Bar& bar, const Json::Value& config)
    : AModule(config, "appbar", id, false, false), box_(Gtk::ORIENTATION_HORIZONTAL, 4) {
  if (config["icon-size"].isUInt()) icon_size_ = config["icon-size"].asUInt();
  if (config["favourites"].isArray())
    for (const auto& f : config["favourites"])
      if (f.isString()) favourites_.push_back(f.asString());

  box_.set_name("niri-appbar");
  if (!id.empty()) box_.get_style_context()->add_class(id);
  box_.get_style_context()->add_class(MODULE_CLASS);
  event_box_.add(box_);

  if (!gIPC) gIPC = std::make_unique<IPC>();
  for (const auto* ev : {"WorkspacesChanged", "WorkspaceActivated",
                         "WorkspaceActiveWindowChanged", "WindowsChanged",
                         "WindowOpenedOrChanged", "WindowFocusChanged", "WindowClosed"})
    gIPC->registerForIPC(ev, this);
}

AppBar::~AppBar() { gIPC->unregisterForIPC(this); }

void AppBar::onEvent(const Json::Value&) { dp.emit(); }

void AppBar::update() {
  auto apps = collect();
  auto sig = signatureOf(apps);
  if (sig != last_signature_) {
    last_signature_ = sig;
    rebuild(apps);
  }
  AModule::update();
}

std::vector<AppBar::AppEntry> AppBar::collect() const {
  std::unordered_map<std::string, AppEntry> by_app;
  auto lock = gIPC->lockData();
  for (const auto& win : gIPC->windows()) {
    auto app_id = win["app_id"].isString() ? win["app_id"].asString() : "";
    if (app_id.empty()) continue;
    auto& e = by_app[app_id];
    e.app_id = app_id;
    e.running = true;
    e.instances++;
    if (win["is_focused"].asBool()) e.focused = true;
    auto wid = win["id"].asUInt();
    if (wid > e.last_window_id) e.last_window_id = wid;
  }

  std::vector<AppEntry> result;
  std::unordered_map<std::string, bool> seen;

  // Favourites first (in config order, even when not running).
  for (const auto& fav : favourites_) {
    auto it = by_app.find(fav);
    if (it != by_app.end()) {
      result.push_back(it->second);
    } else {
      result.push_back({fav, false, false, 0, 0});
    }
    seen[fav] = true;
  }

  // Running non-favourites, sorted by app_id.
  std::vector<std::string> rest;
  for (const auto& [id, _] : by_app)
    if (!seen.count(id)) rest.push_back(id);
  std::sort(rest.begin(), rest.end());
  for (const auto& id : rest) result.push_back(by_app.at(id));

  return result;
}

std::string AppBar::signatureOf(const std::vector<AppEntry>& apps) {
  std::string sig;
  for (const auto& a : apps)
    sig += a.app_id + (a.running ? "r" : "s") + (a.focused ? "f" : "-") +
           std::to_string(a.instances) + "|";
  return sig;
}

std::string AppBar::launchCommandFor(const std::string& app_id) {
  auto info = IconLoader::get_app_info_from_app_id_list(app_id);
  if (info) {
    auto exec = info->get_commandline();
    if (!exec.empty()) return exec;
  }
  return app_id;
}

void AppBar::rebuild(const std::vector<AppEntry>& apps) {
  for (auto* child : box_.get_children()) box_.remove(*child);

  for (const auto& app : apps) {
    auto* button = Gtk::make_managed<Gtk::Button>();
    button->set_relief(Gtk::RELIEF_NONE);
    button->get_style_context()->add_class("app");
    if (app.running) button->get_style_context()->add_class("running");
    if (app.focused) button->get_style_context()->add_class("focused");

    auto* content = Gtk::make_managed<Gtk::Box>(Gtk::ORIENTATION_VERTICAL, 0);
    content->set_valign(Gtk::ALIGN_CENTER);

    auto* image = Gtk::make_managed<Gtk::Image>();
    auto info = IconLoader::get_app_info_from_app_id_list(app.app_id);
    if (loadIcon(*image, info, icon_size_)) {
      content->pack_start(*image, false, false, 0);
    } else {
      auto* fb = Gtk::make_managed<Gtk::Label>(app.app_id.substr(0, 3));
      fb->get_style_context()->add_class("app-fallback");
      content->pack_start(*fb, false, false, 0);
    }

    if (app.running) {
      auto* dash = Gtk::make_managed<DashBar>(app.instances, icon_size_, app.focused);
      dash->get_style_context()->add_class("app-dash");
      content->pack_start(*dash, false, false, 0);
    }

    button->add(*content);
    button->set_tooltip_text(app.running
                                 ? app.app_id + " (" + std::to_string(app.instances) + ")"
                                 : app.app_id + " (not running)");

    const auto app_id = app.app_id;
    const auto win_id = app.last_window_id;
    const bool running = app.running;

    button->add_events(Gdk::BUTTON_PRESS_MASK | Gdk::SCROLL_MASK);

    // Left = focus/launch, middle = close all. connect with after=false so our
    // handler runs before Gtk::Button's default (which would consume button 1).
    button->signal_button_press_event().connect(
        [app_id, win_id, running](GdkEventButton* ev) -> bool {
          if (ev->type != GDK_BUTTON_PRESS) return false;
          if (ev->button == 1) {
            if (running && win_id > 0) sendAction("FocusWindow", win_id);
            else Glib::spawn_command_line_async(launchCommandFor(app_id));
            return true;
          }
          if (ev->button == 2 && running) {
            auto lock = gIPC->lockData();
            for (const auto& win : gIPC->windows())
              if (win["app_id"].asString() == app_id)
                sendAction("CloseWindow", win["id"].asUInt());
            return true;
          }
          return false;
        },
        false);

    // Scroll = cycle through this app's windows by focus order.
    button->signal_scroll_event().connect(
        [app_id, running](GdkEventScroll* ev) -> bool {
          if (!running || ev->type != GDK_SCROLL) return false;
          if (ev->direction != GDK_SCROLL_UP && ev->direction != GDK_SCROLL_DOWN) return false;

          struct Win { unsigned id; uint64_t ts; bool focused; };
          std::vector<Win> wins;
          {
            auto lock = gIPC->lockData();
            for (const auto& win : gIPC->windows()) {
              if (win["app_id"].asString() != app_id) continue;
              const auto& ts = win["focus_timestamp"];
              uint64_t t = ts.isObject()
                               ? ts["secs"].asUInt64() * 1000000000ULL + ts["nanos"].asUInt64()
                               : ts.asUInt64();
              wins.push_back({win["id"].asUInt(), t, win["is_focused"].asBool()});
            }
          }
          if (wins.empty()) return true;
          std::sort(wins.begin(), wins.end(), [](const Win& a, const Win& b) { return a.ts > b.ts; });

          size_t idx = 0;
          for (size_t i = 0; i < wins.size(); ++i)
            if (wins[i].focused) { idx = i; break; }

          idx = (ev->direction == GDK_SCROLL_DOWN) ? (idx + 1) % wins.size()
                                                   : (idx == 0 ? wins.size() - 1 : idx - 1);
          sendAction("FocusWindow", wins[idx].id);
          return true;
        });

    box_.pack_start(*button, false, false, 0);
  }
  box_.show_all();
}

}  // namespace waybar::modules::niri
