#include "modules/kiro_usage.hpp"

#include <fcntl.h>
#include <json/json.h>
#include <spdlog/spdlog.h>
#include <unistd.h>

#include <algorithm>
#include <cairo.h>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <regex>
#include <sstream>
#include <sys/select.h>
#include <sys/wait.h>
#include <csignal>

#include "util/command.hpp"

// The test seam: the unit tests link these two definitions, so including its
// declarations here makes declaration/definition drift a compile error instead
// of a link error. Relative path on purpose — test/ is not on the main
// include path.
#include "../../test/kiro_usage_internal.hpp"

namespace waybar::modules {

namespace {

// Kiro's management API region differs from the token's IDC/SSO region
// (eu-west-1 -> eu-central-1 etc.); without this the DNS lookup fails.
// Ported 1:1 from the GNOME extension.
std::string apiRegion(const std::string& region) {
  static const std::map<std::string, std::string> kMap = {
      {"us-west-1", "us-east-1"},      {"us-west-2", "us-east-1"},
      {"us-east-2", "us-east-1"},      {"ap-southeast-1", "us-east-1"},
      {"ap-southeast-2", "us-east-1"}, {"ap-northeast-1", "us-east-1"},
      {"ap-south-1", "us-east-1"},     {"eu-west-1", "eu-central-1"},
      {"eu-west-2", "eu-central-1"},   {"eu-west-3", "eu-central-1"},
      {"eu-north-1", "eu-central-1"},  {"eu-south-1", "eu-central-1"},
      {"eu-south-2", "eu-central-1"},  {"eu-central-2", "eu-central-1"},
  };
  auto it = kMap.find(region);
  return it != kMap.end() ? it->second : (region.empty() ? "us-east-1" : region);
}

std::string urlEncode(const std::string& s) {
  static const char* kHex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += kHex[c >> 4];
      out += kHex[c & 15];
    }
  }
  return out;
}

// Escape a string for embedding inside a curl-config double-quoted value.
std::string curlConfigEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    out += c;
  }
  return out;
}

// "2026-09-18T11:36:51.64485187Z" -> time_point (fractional digits ignored).
std::optional<std::chrono::system_clock::time_point> parseIso(const std::string& s) {
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0;
  if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &sec) < 6)
    return std::nullopt;
  std::tm tm{};
  tm.tm_year = y - 1900;
  tm.tm_mon = mo - 1;
  tm.tm_mday = d;
  tm.tm_hour = h;
  tm.tm_min = mi;
  tm.tm_sec = sec;
  time_t t = timegm(&tm);
  if (t == static_cast<time_t>(-1)) return std::nullopt;
  return std::chrono::system_clock::from_time_t(t);
}

std::string secondsToDate(double epochSeconds) {
  if (!(epochSeconds > 0)) return {};
  // Kiro sends seconds; values above 1e12 are already milliseconds.
  double sec = epochSeconds < 1e12 ? epochSeconds : epochSeconds / 1000.0;
  std::time_t t = static_cast<std::time_t>(sec);
  std::tm tm{};
  gmtime_r(&t, &tm);
  char buf[16];
  std::strftime(buf, sizeof buf, "%Y-%m-%d", &tm);
  return buf;
}

std::string clockTime() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_r(&t, &tm);
  char buf[16];
  std::strftime(buf, sizeof buf, "%H:%M:%S", &tm);
  return buf;
}

std::string xmlEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      default: out += c;
    }
  }
  return out;
}

std::string fmtCredits(double v) {
  // Trim trailing zeros like the extension's Number formatting (6.34 not 6.340)
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.2f", v);
  std::string s(buf);
  if (s.find('.') != std::string::npos) {
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
  }
  return s;
}

}  // namespace

// Parse `kiro-cli whoami --format json` output: a leading JSON identity line,
// then a "Profile:" block whose last non-empty line is the profile ARN.
// Pure, so the unit tests link the real production definition (see
// test/kiro_usage_internal.hpp).
std::optional<std::string> parseWhoamiOutput(const std::string& raw) {
  std::vector<std::string> lines;
  std::istringstream in(raw);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();  // CRLF output
    lines.push_back(line);
  }
  auto it = std::find(lines.begin(), lines.end(), "Profile:");
  if (it == lines.end()) return std::nullopt;
  // Last non-empty line of the block (the block runs to end of output).
  for (auto b = lines.end(); b != lines.begin();) {
    --b;
    if (!b->empty()) {
      if (b->rfind("arn:", 0) == 0) return *b;
      return std::nullopt;
    }
  }
  return std::nullopt;
}

// Pick which profile the module queries: an explicit config override (by
// profile name or ARN) wins, then the profile kiro-cli reports as active
// (ARN first, then name), then the first profile — preserving the old
// single-profile behavior. `active` is {name, arn} from `kiro-cli whoami`.
// Pure, so the unit tests link the real production definition (see
// test/kiro_usage_internal.hpp).
std::optional<std::string> selectProfileArn(
    const Json::Value& profiles, const std::string& overrideName,
    const std::optional<std::pair<std::string, std::string>>& active) {
  if (!profiles.isArray() || profiles.size() == 0) return std::nullopt;
  auto arnOf = [](const Json::Value& obj) { return obj.get("arn", "").asString(); };

  if (!overrideName.empty()) {
    for (const auto& p : profiles) {
      if (p.get("profileName", "").asString() == overrideName || arnOf(p) == overrideName) {
        std::string arn = arnOf(p);
        if (!arn.empty()) return arn;
      }
    }
    // No match: fall through so the active/first-profile rules still apply.
  }

  if (active) {
    if (!active->second.empty()) {
      for (const auto& p : profiles) {
        if (arnOf(p) == active->second) return active->second;
      }
    }
    if (!active->first.empty()) {
      for (const auto& p : profiles) {
        if (p.get("profileName", "").asString() == active->first) {
          std::string arn = arnOf(p);
          if (!arn.empty()) return arn;
        }
      }
    }
  }

  std::string first = arnOf(profiles[0u]);
  if (!first.empty()) return first;
  return std::nullopt;
}

KiroUsage::KiroUsage(const std::string& id, const Json::Value& config)
    : AModule(config, "kiro-usage", id, /*enable_click=*/true) {
  box_.set_name("kiro-usage");
  box_.get_style_context()->add_class("kiro-usage");

  // Lobe Icons kiro glyph (lobehub/lobe-icons, dark variant), scaled to the
  // dial size; falls back to the old "K" letter if the PNG is absent.
  const std::string iconPath =
      Glib::build_filename(Glib::get_user_data_dir(), "icons", "waybar", "kiro.png");
  try {
    auto pixbuf = Gdk::Pixbuf::create_from_file(iconPath);
    iconImage_.set(pixbuf->scale_simple(16, 16, Gdk::INTERP_BILINEAR));
    iconImage_.set_halign(Gtk::ALIGN_CENTER);
    iconImage_.set_valign(Gtk::ALIGN_CENTER);
  } catch (const Glib::Error& e) {
    spdlog::warn("kiro-usage: icon {} unavailable ({}), using letter", iconPath,
                 std::string(e.what()));
    iconLabel_.set_text("K");
    iconLabel_.get_style_context()->add_class("kiro-letter");
  }
  // Credits pill: solid rounded track + fill (reference style), colour by
  // usage level. Drawn, not glyphs, so it reads as one continuous bar.
  box_.pack_start(iconImage_, false, false, 0);
  box_.pack_start(iconLabel_, false, false, 0);
  bar_.set_size_request(56, 12);
  bar_.set_halign(Gtk::ALIGN_CENTER);
  bar_.set_valign(Gtk::ALIGN_CENTER);
  bar_.signal_draw().connect(
      sigc::mem_fun(*this, &KiroUsage::onDrawBar));
  box_.pack_start(bar_, false, false, 0);
  event_box_.add(box_);

  box_.set_tooltip_markup("Kiro Usage");

  interval_ = std::chrono::seconds(config_["interval"].isNumeric() ? config_["interval"].asInt64()
                                                                   : std::chrono::seconds(300).count());
  if (interval_ < std::chrono::seconds(10)) interval_ = std::chrono::seconds(10);
  // While every fetch fails (typically a stale kiro-cli token at boot), retry
  // much sooner so the widget self-heals as soon as the token is usable again.
  failInterval_ = std::chrono::seconds(
      config_["interval-fail"].isNumeric() ? config_["interval-fail"].asInt64() : 60);
  if (failInterval_ < std::chrono::seconds(15)) failInterval_ = std::chrono::seconds(15);
  if (failInterval_ > interval_) failInterval_ = interval_;
  if (config_["gateway-url"].isString()) gatewayUrl_ = config_["gateway-url"].asString();
  if (config_["gateway-api-key"].isString()) gatewayKey_ = config_["gateway-api-key"].asString();
  if (config_["profile-name"].isString()) profileNameOverride_ = config_["profile-name"].asString();

  // sleep_for returns early on wake_up(), so a click restarts the cycle
  // immediately instead of queued behind the remaining wait.
  thread_ = [this] {
    for (;;) {
      const bool ok = fetchUsage();
      dp.emit();
      thread_.sleep_for(ok ? interval_ : failInterval_);
    }
  };
}

auto KiroUsage::doAction(const std::string& name) -> void {
  // Clicking re-checks usage immediately (in addition to any user on-click).
  if (name == "on-click") thread_.wake_up();
  AModule::doAction(name);
}

// ---------------------------------------------------------------- fetch ----

bool KiroUsage::fetchUsage() {
  std::optional<Usage> usage;
  if (!gatewayUrl_.empty()) usage = fetchViaGateway();
  if (!usage) usage = requestUsage(true);
  // Last resort (same as the GNOME extension): run kiro-cli's own /usage.
  // This also refreshes kiro-cli's token DB as a side effect, so the next
  // cycle's API path usually succeeds on its own — that is the self-heal.
  if (!usage) usage = fetchViaKiroCli();
  std::lock_guard<std::mutex> lock(mutex_);
  lastFetchFailed_ = !usage.has_value();
  if (usage) {
    usage_ = std::move(usage);
    lastUpdated_ = clockTime();
  } else if (lastUpdated_.empty()) {
    lastUpdated_ = "error";
  }
  return usage_.has_value();
}

std::optional<KiroUsage::Usage> KiroUsage::fetchViaGateway() {
  std::string url = gatewayUrl_;
  while (!url.empty() && url.back() == '/') url.pop_back();
  url += "/usage";
  std::ostringstream cfg;
  cfg << "url = \"" << curlConfigEscape(url) << "\"\n";
  if (!gatewayKey_.empty())
    cfg << "header = \"Authorization: Bearer " << curlConfigEscape(gatewayKey_) << "\"\n";
  auto body = runCurl(cfg.str());
  if (!body) return std::nullopt;
  Json::Value json;
  std::string err;
  Json::CharReaderBuilder rb;
  std::istringstream is(*body);
  if (!Json::parseFromStream(rb, is, &json, &err)) return std::nullopt;
  Usage u;
  u.total = json.get("total", 0.0).asDouble();
  u.used = json.get("used", 0.0).asDouble();
  u.percentage = json.get("percentage", u.total > 0 ? (u.used / u.total) * 100 : 0).asDouble();
  if (json.get("reset_date", "").isString()) u.resetDate = json["reset_date"].asString();
  if (json.get("plan_name", "").isString()) u.planName = json["plan_name"].asString();
  if (json.get("overages", "").isString()) u.overages = json["overages"].asString();
  return u;
}

std::optional<KiroUsage::Usage> KiroUsage::fetchViaKiroCli() {
  // kiro-cli prints a TUI-ish /usage report; it can be slow (auth refresh +
  // model list), so bound it well beyond the curl/sqlite default.
  auto out = runCmd({"kiro-cli", "chat", "--no-interactive", "/usage"}, 45);
  if (!out) return std::nullopt;
  return parseCliOutput(*out);
}

// Strip ANSI: CSI sequences (\x1b[...final-byte) and OSC (\x1b]...BEL).
static std::string stripAnsi(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == 0x1b && i + 1 < s.size()) {
      if (s[i + 1] == '[') {
        size_t j = i + 2;
        for (; j < s.size(); ++j) {
          char c = s[j];
          if (isalpha(c)) break;
        }
        if (j < s.size()) i = j;  // drop the whole sequence
      } else if (s[i + 1] == ']') {
        size_t j = s.find('\x07', i + 2);
        if (j != std::string::npos) i = j;
        else break;
      }
    } else {
      out += s[i];
    }
  }
  return out;
}

static std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t");
  return s.substr(b, e - b + 1);
}

// Parse the (ANSI-free) `kiro-cli chat /usage` report. Real output shape:
//   Estimated Usage | resets on 2026-10-01 | KIRO PRO
//   Credits (1020.78 of 1000 covered in plan)
//   <bar> 102.1%
std::optional<KiroUsage::Usage> KiroUsage::parseCliOutput(const std::string& rawOutput) {
  Usage u;
  bool gotCredits = false;
  static const std::regex creditsRe(
      "Credits\\s*\\(([0-9]+(?:\\.[0-9]+)?)\\s+of\\s+([0-9]+(?:\\.[0-9]+)?)\\s+covered");
  static const std::regex resetRe("resets on (\\d{4}-\\d{2}-\\d{2})");
  static const std::regex overRe("Overages:\\s*(.+)");
  std::istringstream lines(stripAnsi(rawOutput));
  std::string line;
  while (std::getline(lines, line)) {
    std::smatch m;
    if (std::regex_search(line, m, creditsRe)) {
      u.used = std::stod(m[1].str());
      u.total = std::stod(m[2].str());
      gotCredits = true;
    }
    if (std::regex_search(line, m, resetRe)) u.resetDate = m[1].str();
    if (std::regex_search(line, m, overRe)) {
      std::string v = trim(m[1].str());
      if (!v.empty()) u.overages = v;
    }
    if (line.find("Estimated Usage") != std::string::npos) {
      // "Estimated Usage | resets on YYYY-MM-DD | PLAN"
      size_t second = line.find('|', line.find('|') + 1);
      if (second != std::string::npos) {
        std::string plan = trim(line.substr(second + 1));
        if (!plan.empty()) u.planName = plan;
      }
    }
  }
  if (!gotCredits) return std::nullopt;
  u.percentage = u.total > 0 ? (u.used / u.total) * 100 : 0;
  return u;
}

std::optional<KiroUsage::Token> KiroUsage::readToken() {
  const std::string db =
      Glib::build_filename(Glib::get_user_data_dir(), "kiro-cli", "data.sqlite3");
  if (!Glib::file_test(db, Glib::FILE_TEST_EXISTS)) return std::nullopt;
  // Same keys/priority as the extension: ODIC (idc) first, then social (desktop).
  for (const auto& [key, idc] : {std::pair{"kirocli:odic:token", true},
                                 {"kirocli:social:token", false}}) {
    auto raw = runCmd({"sqlite3", "-json", db,
                       std::string("SELECT value FROM auth_kv WHERE key = '") + key + "'"});
    if (!raw || raw->empty()) continue;
    Json::Value rows, tokenJson;
    std::string err;
    Json::CharReaderBuilder rb;
    {
      std::istringstream is(*raw);
      if (!Json::parseFromStream(rb, is, &rows, &err) || !rows.isArray() || rows.empty())
        continue;
    }
    {
      std::istringstream is(rows[0u].get("value", "").asString());
      if (!Json::parseFromStream(rb, is, &tokenJson, &err)) continue;
    }
    Token t;
    t.access = tokenJson.get("access_token", "").asString();
    t.refresh = tokenJson.get("refresh_token", "").asString();
    if (t.access.empty() || t.refresh.empty()) continue;
    t.region = tokenJson.get("region", "us-east-1").asString();
    t.idc = idc;
    if (auto exp = parseIso(tokenJson.get("expires_at", "").asString()))
      t.expires = *exp;
    else
      t.expires = std::chrono::system_clock::now() + std::chrono::hours(1);
    if (idc) {
      // ODIC needs the client credentials from the device-registration row.
      auto regRaw = runCmd({"sqlite3", "-json", db,
                            "SELECT value FROM auth_kv WHERE key = "
                            "'kirocli:odic:device-registration'"});
      if (regRaw && !regRaw->empty()) {
        Json::Value regRows, reg;
        std::istringstream is1(*regRaw);
        if (Json::parseFromStream(rb, is1, &regRows, &err) && regRows.isArray() &&
            !regRows.empty()) {
          std::istringstream is2(regRows[0u].get("value", "").asString());
          if (Json::parseFromStream(rb, is2, &reg, &err)) {
            t.clientId = reg.get("client_id", "").asString();
            t.clientSecret = reg.get("client_secret", "").asString();
          }
        }
      }
    }
    return t;
  }
  return std::nullopt;
}

std::optional<KiroUsage::Token> KiroUsage::refreshToken(const Token& token) {
  std::string url, body;
  if (token.idc) {
    url = "https://oidc." + token.region + ".amazonaws.com/token";
    body = "{\"clientId\":\"" + curlConfigEscape(token.clientId) +
           "\",\"clientSecret\":\"" + curlConfigEscape(token.clientSecret) +
           "\",\"refreshToken\":\"" + curlConfigEscape(token.refresh) +
           "\",\"grantType\":\"refresh_token\"}";
  } else {
    url = "https://prod." + token.region + ".auth.desktop.kiro.dev/refreshToken";
    body = "{\"refreshToken\":\"" + curlConfigEscape(token.refresh) + "\"}";
  }
  std::ostringstream cfg;
  cfg << "url = \"" << curlConfigEscape(url) << "\"\n"
      << "request = POST\n"
      << "header = \"Content-Type: application/json\"\n"
      << "data = \"" << curlConfigEscape(body) << "\"\n";
  auto resp = runCurl(cfg.str());
  if (!resp) return std::nullopt;
  Json::Value json;
  std::string err;
  Json::CharReaderBuilder rb;
  std::istringstream is(*resp);
  if (!Json::parseFromStream(rb, is, &json, &err)) return std::nullopt;
  std::string access = json.get("accessToken", "").asString();
  if (access.empty()) return std::nullopt;
  Token fresh = token;
  fresh.access = access;
  if (!token.idc && json.get("refreshToken", "").isString())
    fresh.refresh = json["refreshToken"].asString();
  long expiresIn = json.get("expiresIn", 3600).asInt64();
  fresh.expires = std::chrono::system_clock::now() + std::chrono::seconds(expiresIn) -
                  std::chrono::minutes(5);
  if (json.get("profileArn", "").isString()) fresh.profileArn = json["profileArn"].asString();
  return fresh;
}

std::optional<std::pair<std::string, std::string>> KiroUsage::activeKiroProfile() {
  auto out = runCmd({"kiro-cli", "whoami", "--format", "json"}, 10);
  if (!out) return std::nullopt;
  auto arn = parseWhoamiOutput(*out);
  if (!arn) return std::nullopt;
  // Profile name = the non-empty line immediately before the arn line.
  std::string name;
  std::istringstream lines(*out);
  std::string line, prev;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (!line.empty() && line.rfind("arn:", 0) == 0) { name = prev; break; }
    if (!line.empty()) prev = line;
  }
  return std::make_pair(name, *arn);
}

std::optional<std::string> KiroUsage::resolveProfileArn(Token& token) {
  std::ostringstream cfg;
  cfg << "url = \"https://management." + apiRegion(token.region) +
         ".kiro.dev/List-Available-Profiles\"\n"
      << "request = POST\n"
      << "header = \"Content-Type: application/json\"\n"
      << "header = \"Authorization: Bearer " << curlConfigEscape(token.access) << "\"\n"
      << "data = \"{}\"\n";
  auto resp = runCurl(cfg.str());
  if (!resp) return std::nullopt;
  Json::Value json;
  std::string err;
  Json::CharReaderBuilder rb;
  std::istringstream is(*resp);
  if (!Json::parseFromStream(rb, is, &json, &err)) return std::nullopt;
  const Json::Value profiles = json.get("profiles", Json::arrayValue);

  auto active = activeKiroProfile();

  // Warn once per fetch if a configured override matches nothing, then let
  // selectProfileArn fall through the active/first rules.
  std::string overrideName = profileNameOverride_;
  if (!overrideName.empty()) {
    bool matched = false;
    for (const auto& p : profiles) {
      if (p.get("profileName", "").asString() == overrideName ||
          p.get("arn", "").asString() == overrideName) {
        matched = true;
        break;
      }
    }
    if (!matched) {
      spdlog::warn("kiro-usage: profile-name '{}' matches no profile; using active/first",
                   overrideName);
      overrideName.clear();  // fall through to active/first instead of returning nullopt
    }
  }

  auto arn = selectProfileArn(profiles, overrideName, active);
  if (!arn) return std::nullopt;
  token.profileArn = *arn;  // harmless cache; selection no longer short-circuits on it
  return arn;
}

std::optional<KiroUsage::Usage> KiroUsage::requestUsage(bool allowRefresh) {
  // Expired (or no token yet): (re)load from kiro-cli, refresh if needed.
  Token token = token_;
  if (!haveToken_ || std::chrono::system_clock::now() >= token.expires) {
    auto fresh = readToken();
    if (!fresh) return std::nullopt;
    token = *fresh;
    if (std::chrono::system_clock::now() >= token.expires) {
      auto refreshed = refreshToken(token);
      if (!refreshed) return std::nullopt;
      token = *refreshed;
    }
  }
  auto arn = resolveProfileArn(token);
  if (!arn) {
    spdlog::warn("kiro-usage: could not resolve profile ARN for region {}", token.region);
    return std::nullopt;
  }
  std::ostringstream cfg;
  cfg << "url = \"https://management." + apiRegion(token.region) + ".kiro.dev/Get-Usage-Limits"
      << "?profileArn=" << urlEncode(*arn) << "&origin=KIRO_CLI&resourceType=CREDIT"
      << "&isEmailRequired=false\"\n"
      << "header = \"Authorization: Bearer " << curlConfigEscape(token.access) << "\"\n";
  auto resp = runCurl(cfg.str());
  if (resp) {
    Json::Value json;
    std::string err;
    Json::CharReaderBuilder rb;
    std::istringstream is(*resp);
    if (Json::parseFromStream(rb, is, &json, &err)) {
      const Json::Value* bucket = nullptr;
      Json::Value list = json.get("usageBreakdownList", Json::arrayValue);
      if (list.isArray()) {
        for (const auto& b : list) {
          if (b.get("resourceType", "").asString() == "CREDIT") {
            bucket = &b;
            break;
          }
        }
        if (!bucket && !list.empty()) bucket = &list[0u];
      }
      if (bucket) {
        Usage u;
        u.used = bucket->get("currentUsageWithPrecision", bucket->get("currentUsage", 0)).asDouble();
        u.total = bucket->get("usageLimitWithPrecision", bucket->get("usageLimit", 0)).asDouble();
        u.percentage = u.total > 0 ? (u.used / u.total) * 100 : 0;
        if (bucket->get("nextDateReset", 0).isNumeric()) {
          auto d = secondsToDate((*bucket)["nextDateReset"].asDouble());
          if (!d.empty()) u.resetDate = d;
        }
        std::string plan =
            json.get("subscriptionInfo", Json::objectValue).get("subscriptionTitle", "").asString();
        if (!plan.empty()) u.planName = plan;
        double overages = bucket->get("currentOveragesWithPrecision",
                                      bucket->get("currentOverages", 0))
                              .asDouble();
        if (overages > 0) u.overages = fmtCredits(overages);
        token_ = token;
        haveToken_ = true;
        return u;
      }
    }
  }
  // curl -f makes 4xx exit nonzero (resp == nullopt). On 401/403-class failure
  // (or a stale token), refresh once and retry — mirrors the extension.
  if (allowRefresh && !resp) {
    auto refreshed = refreshToken(token);
    if (refreshed) {
      token_ = *refreshed;
      haveToken_ = true;
      return requestUsage(false);
    }
  }
  return std::nullopt;
}

// ------------------------------------------------------- process helpers ----

std::optional<std::string> KiroUsage::runCmd(const std::vector<std::string>& argv,
                                             int timeoutSec) {
  int fd[2];
  if (pipe2(fd, O_CLOEXEC) != 0) return std::nullopt;
  pid_t pid = fork();
  if (pid < 0) {
    close(fd[0]);
    close(fd[1]);
    return std::nullopt;
  }
  if (pid == 0) {
    close(fd[0]);
    dup2(fd[1], STDOUT_FILENO);
    close(fd[1]);
    int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
      dup2(devnull, STDERR_FILENO);
      close(devnull);
    }
    std::vector<char*> args;
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    execvp(args[0], args.data());
    _exit(127);
  }
  close(fd[1]);
  // Bounded read: a hung child (e.g. kiro-cli waiting on a login prompt) must
  // never wedge the worker thread.
  std::string out;
  char buf[4096];
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSec);
  bool timedOut = false;
  while (true) {
    if (std::chrono::steady_clock::now() >= deadline) {
      timedOut = true;
      break;
    }
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd[0], &set);
    struct timeval tv;
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                              std::chrono::steady_clock::now());
    tv.tv_sec = remaining.count() / 1000;
    tv.tv_usec = (remaining.count() % 1000) * 1000;
    int sel = select(fd[0] + 1, &set, nullptr, nullptr, &tv);
    if (sel < 0) {
      if (errno == EINTR) continue;
      timedOut = true;
      break;
    }
    if (sel == 0) {  // timed out in select
      timedOut = true;
      break;
    }
    ssize_t n = read(fd[0], buf, sizeof buf);
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (n == 0) break;  // EOF
    out.append(buf, n);
  }
  if (timedOut) kill(pid, SIGKILL);
  close(fd[0]);
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (timedOut) return std::nullopt;
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return std::nullopt;
  return out;
}

std::optional<std::string> KiroUsage::runCurl(const std::string& curlConfig) {
  // Token/secret-bearing config goes through a 0600 temp file (never argv),
  // read by curl via -K. -f makes any HTTP error a nonzero exit.
  char tmpl[] = "/tmp/waybar-kiro-XXXXXX";
  int fd = mkstemp(tmpl);
  if (fd < 0) return std::nullopt;
  std::string full = "silent\nshow-error\nmax-time = 10\nfail\n" + curlConfig;
  ssize_t written = write(fd, full.data(), full.size());
  close(fd);
  if (written != static_cast<ssize_t>(full.size())) {
    unlink(tmpl);
    return std::nullopt;
  }
  auto out = runCmd({"curl", "-K", tmpl});
  unlink(tmpl);
  return out;
}

// ------------------------------------------------------------- rendering ----

void KiroUsage::publishUi() {
  std::optional<Usage> usage;
  std::string updated;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    usage = usage_;
    updated = lastUpdated_;
  }
  if (usage) {
    drawnPct_ = usage->percentage;
    bar_.queue_draw();
    // Tooltip: same rows as the GNOME extension's popup menu.
    char pbuf[16];
    std::snprintf(pbuf, sizeof pbuf, "%.1f%%", usage->percentage);
    std::ostringstream tip;
    tip << "<b>Kiro Usage</b>\nCredits: " << fmtCredits(usage->used) << " / "
        << fmtCredits(usage->total) << " (" << pbuf << ")\n";
    if (usage->planName) tip << "Plan: " << xmlEscape(*usage->planName) << "\n";
    tip << "Resets: " << (usage->resetDate ? xmlEscape(*usage->resetDate) : "—") << "\n";
    tip << "Overages: " << (usage->overages ? xmlEscape(*usage->overages) : "—") << "\n";
    if (!updated.empty()) tip << "<span size='small' foreground='#94a3b8'>Last updated: "
                              << xmlEscape(updated) << "</span>";
    box_.set_tooltip_markup(tip.str());
  } else {
    drawnPct_ = -1;  // empty track
    bar_.queue_draw();
    box_.set_tooltip_markup(
        "<b>Kiro Usage</b>\n<span size='small' foreground='#94a3b8'>Last updated: "
        + xmlEscape(updated.empty() ? "never" : updated) + "</span>");
  }
}

// Solid rounded pill (reference style): dim track + coloured fill, hue
// tracks usage level. Main-thread only, like everything GTK in here.
auto KiroUsage::onDrawBar(const Cairo::RefPtr<Cairo::Context>& cr) -> bool {
  const auto alloc = bar_.get_allocation();
  const double w = alloc.get_width(), h = alloc.get_height();
  if (w <= 2 || h <= 2) return true;

  auto pill = [](const Cairo::RefPtr<Cairo::Context>& cr, double ww, double hh) {
    const double r = hh / 2.0;
    cr->arc(ww - r, r, r, -M_PI_2, M_PI_2);
    cr->arc(r, r, r, M_PI_2, 3 * M_PI_2);
    cr->close_path();
  };

  // Track: the extension's .kiro-usage-bar-bg — translucent white rather than
  // an opaque grey, so it picks up whatever sits behind it exactly like the
  // GNOME panel does. A 1px hairline inset by half a pixel keeps the stroke
  // inside the pill's rounded edge instead of straddling it.
  auto pill_inset = [&pill](const Cairo::RefPtr<Cairo::Context>& cr, double ww, double hh) {
    cr->save();
    cr->translate(0.5, 0.5);
    pill(cr, ww - 1.0, hh - 1.0);
    cr->restore();
  };

  cr->set_source_rgba(1.0, 1.0, 1.0, 0.15);
  pill(cr, w, h);
  cr->fill();

  cr->set_source_rgba(1.0, 1.0, 1.0, 0.10);
  cr->set_line_width(1.0);
  pill_inset(cr, w, h);
  cr->stroke();

  if (drawnPct_ >= 0) {
    const double pct = std::min(100.0, drawnPct_);
    if (pct > 0) {
      // Same three states, colours and thresholds as the extension's
      // _updateProgressBar: <50% blue, <80% amber, otherwise red.
      double r, g, b;
      if (pct < 50)      { r = 0x60; g = 0xa5; b = 0xfa; }  // #60a5fa
      else if (pct < 80) { r = 0xfb; g = 0xbf; b = 0x24; }  // #fbbf24
      else               { r = 0xb9; g = 0x1c; b = 0x1c; }  // #b91c1c
      cr->set_source_rgb(r / 255.0, g / 255.0, b / 255.0);
      pill(cr, std::max(h, pct / 100.0 * w), h);  // min width = a round dot
      cr->fill();
    }
  }
  return true;
}

auto KiroUsage::update() -> void {
  publishUi();
  AModule::update();
}

}  // namespace waybar::modules
