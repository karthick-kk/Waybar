#pragma once

#include <gdkmm/pixbuf.h>
#include <gtkmm/box.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/image.h>
#include <gtkmm/label.h>
#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "AModule.hpp"
#include "util/sleeper_thread.hpp"

namespace waybar::modules {

// Kiro credits usage widget: "<kiro icon> <used %>", tooltip mirrors the
// GNOME extension's popup (credits, plan, reset date, overages, last update).
// Data pipeline ported from kiro-usage-gnomeextension/extension.js:
// kiro-cli's sqlite auth token -> OIDC refresh when expired -> Kiro management
// API Get-Usage-Limits (or an optional gateway /usage endpoint).
class KiroUsage : public AModule {
 public:
  KiroUsage(const std::string& id, const Json::Value& config);
  auto update() -> void override;
  auto doAction(const std::string& name) -> void override;

 private:
  struct Usage {
    double used = 0.0;
    double total = 0.0;
    double percentage = 0.0;
    std::optional<std::string> resetDate;
    std::optional<std::string> planName;
    std::optional<std::string> overages;
  };

  struct Token {
    std::string access;
    std::string refresh;
    std::string region = "us-east-1";
    std::string profileArn;
    std::string clientId;
    std::string clientSecret;
    bool idc = false;  // false = social/desktop auth
    std::chrono::system_clock::time_point expires{};
  };

  bool fetchUsage();                       // full pipeline, publishes to UI state
  std::optional<Usage> fetchViaGateway();  // optional "gateway-url" path
  std::optional<Usage> fetchViaKiroCli();  // `kiro-cli chat /usage` parse (also refreshes the token DB)
  std::optional<Usage> parseCliOutput(const std::string& rawOutput);
  std::optional<Token> readToken();
  std::optional<Token> refreshToken(const Token& token);
  std::optional<std::string> resolveProfileArn(Token& token);
  std::optional<std::pair<std::string, std::string>> activeKiroProfile();  // {name, arn}
  std::optional<Usage> requestUsage(bool allowRefresh);

  // Process helpers (worker-thread only; all synchronous, all bounded).
  std::optional<std::string> runCurl(const std::string& curlConfig);  // config via 0600 temp file
  std::optional<std::string> runCmd(const std::vector<std::string>& argv, int timeoutSec = 10);

  void publishUi();
  bool onDrawBar(const Cairo::RefPtr<Cairo::Context>& cr);

  Gtk::Box box_;
  Gtk::Image iconImage_;
  Gtk::Label iconLabel_;  // fallback when the icon PNG is missing
  Gtk::DrawingArea bar_;  // credits pill, painted in onDrawBar

  util::SleeperThread thread_;
  std::chrono::seconds interval_;
  std::chrono::seconds failInterval_;  // shorter cadence while the fetch is failing
  std::string gatewayUrl_;
  std::string gatewayKey_;
  std::string profileNameOverride_;  // "profile-name" config option

  // Worker-thread only (never touched by the GUI):
  Token token_;
  bool haveToken_ = false;

  // Published for the main thread, guarded by mutex_:
  std::mutex mutex_;
  std::optional<Usage> usage_;
  bool lastFetchFailed_ = false;
  std::string lastUpdated_;  // "never" / "error" / HH:MM:SS
  double drawnPct_ = -1;     // pill fill for onDrawBar; -1 = unknown/failed
};

}  // namespace waybar::modules
