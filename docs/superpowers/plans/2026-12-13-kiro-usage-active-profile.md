# kiro-usage Active-Profile Selection — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The kiro-usage module selects the kiro-cli *active* profile by default (so the bar shows the new credit-pooling profile `KIRO CREDIT POOLING`), overridable by a `profile-name` option, falling back to the first profile when neither resolves.

**Architecture:** Two pure, unit-tested free functions in `src/modules/kiro_usage.cpp` (declared in an anonymous namespace, exposed to tests via a new `test/kiro_usage_internal.hpp`): `parseWhoamiOutput` (parses `kiro-cli whoami --format json`) and `selectProfileArn` (config override → active profile → first). `resolveProfileArn()` is rewritten to gather the profile list and delegate to `selectProfileArn`; a new `activeKiroProfile()` runs `kiro-cli whoami` via the existing bounded `runCmd`. No changes to usage parsing, rendering, or the dead CLI-report path.

**Tech Stack:** C++20, jsoncpp, Catch2 3.4, glibmm (test target already links gtkmm/glibmm), meson/ninja.

**Spec:** `docs/superpowers/specs/2026-12-13-kiro-usage-active-profile-design.md`

## Global Constraints

- Build: `ninja -C ~/dev/tools/waybar/build`; install `cp -f build/waybar ~/.local/bin/waybar`.
- Tests: `meson test -C ~/dev/tools/waybar/build utils`.
- Restart: SIGUSR2 re-reads **config only** — a code change needs a real process restart (capture `/proc/<pid>/environ`, SIGTERM → wait → SIGKILL, relaunch `~/.local/bin/waybar -c ~/.config/waybar/config.niri` detached). Never SIGUSR1.
- `kiro-cli` on PATH is an agent wrapper; only `whoami --format json` is headless-usable. Do not "fix" the `/usage` path.
- Real `whoami --format json` output (captured 2026-12-13) is exactly:
  ```
  {"accountType":"IamIdentityCenter","startUrl":"https://d-9367077c28.awsapps.com/start","region":"eu-west-1","email":"karthick.k@ericsson.com"}

  Profile:
  Ericsson-Global
  arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN
  ```
- Real profile list has two entries, in this order: `BCSS-PDU-CNS-MCPUserON` (`arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU`) then `Ericsson-Global` (`arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN`).
- Attribution: end every commit message with `Co-Authored-By: Claude Code <noreply@anthropic.com>`.
- The working tree already has uncommitted `kiro_usage` pill-rendering WIP; do not revert it, and do not commit it as part of these tasks.

## Review Focus

1. `whoami` fails / `kiro-cli` missing (command not found, nonzero exit, timeout) → must silently fall back to first profile without breaking the fetch (no crash, no nullopt where the old code succeeded).
2. `whoami` output malformed (JSON but no `Profile:` block, `Profile:` with no ARN line, empty output) → fall back to first profile.
3. `profile-name` override that matches **no** profile → warn and fall through to the active-profile path, not a hard failure of the whole fetch.
4. `profile-name` that matches **by ARN** vs **by name** → both select the right entry.
5. `usageBreakdownList` still parsed for the pooling profile exactly as for standalone (already true; the regression risk is `resolveProfileArn` returning the wrong ARN, so Task 3's tests pin selection, and Task 4's live check pins the end-to-end tooltip).

---

## File Structure

- `src/modules/kiro_usage.cpp` — add `#include <json/json.h>` (already present), the two pure functions in the existing anonymous namespace region, `activeKiroProfile()` member, rewrite `resolveProfileArn()`.
- `include/modules/kiro_usage.hpp` — declare `activeKiroProfile()` (private), add `std::string profileNameOverride_;` member.
- `test/kiro_usage_internal.hpp` — **new**; `namespace waybar::modules::kiro_test { std::optional<std::string> parseWhoamiOutput(const std::string&); std::optional<std::string> selectProfileArn(const Json::Value& profiles, const std::string& overrideName, const std::optional<std::pair<std::string,std::string>>& active); }` — mirrors the static helpers' semantics so tests exercise the real production implementation.
- `test/utils/kiro_usage.cpp` — **new** test file.
- `test/utils/meson.build` — add `'kiro_usage.cpp'` and `'../../src/modules/kiro_usage.cpp'` to `test_src`.
- `~/.config/waybar/config.niri` — one commented example under `kiro-usage`.

Design note on testability: the pure functions are implemented as `static` in the anonymous namespace. To let tests link them without dragging in the GTK-bearing class, they are **also** given external-linkage forward definitions in `test/kiro_usage_internal.hpp` that the tests include, and the plan's Task 1 has the implementer define them (non-static, inside `waybar::modules`) — one definition, used by both module and tests. (If the implementer finds a cleaner seam, e.g. a tiny `kiro_profile.hpp/cpp` unit, they may take it; the requirement is that tests call the *exact* production code, not a copy — record it as a ledger ruling.)

---

### Task 1: `parseWhoamiOutput` — pure parser for `kiro-cli whoami`

**Files:**
- Create: `test/kiro_usage_internal.hpp`
- Modify: `src/modules/kiro_usage.cpp` (add functions near top anonymous namespace; declarations in the header)
- Test: `test/utils/kiro_usage.cpp` (create)
- Modify: `test/utils/meson.build`

**Interfaces:**
- Produces: `std::optional<std::string> waybar::modules::parseWhoamiOutput(const std::string& raw)` — returns the ARN from the `Profile:` block's last non-empty line if it starts with `arn:`, else `nullopt`. Ignores the leading JSON line and blank lines.

- [ ] **Step 1: Write the failing tests**

Create `test/utils/kiro_usage.cpp`:
```cpp
#include "kiro_usage_internal.hpp"

#if __has_include(<catch2/catch_test_macros.hpp>)
#include <catch2/catch_test_macros.hpp>
#else
#include <catch2/catch.hpp>
#endif

using waybar::modules::parseWhoamiOutput;

TEST_CASE("whoami: parses the profile ARN from the real output shape", "[kiro][whoami]") {
  const std::string out =
      R"({"accountType":"IamIdentityCenter","region":"eu-west-1","email":"k@ericsson.com"}

Profile:
Ericsson-Global
arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN
)";
  auto arn = parseWhoamiOutput(out);
  REQUIRE(arn.has_value());
  CHECK(*arn == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("whoami: no Profile block yields nullopt", "[kiro][whoami]") {
  CHECK_FALSE(parseWhoamiOutput(R"({"accountType":"IamIdentityCenter"})").has_value());
}

TEST_CASE("whoami: Profile block without an arn line yields nullopt", "[kiro][whoami]") {
  CHECK_FALSE(parseWhoamiOutput("Profile:\nEricsson-Global\n").has_value());
}

TEST_CASE("whoami: empty/garbage output yields nullopt", "[kiro][whoami]") {
  CHECK_FALSE(parseWhoamiOutput("").has_value());
  CHECK_FALSE(parseWhoamiOutput("not json\nnot a profile\n").has_value());
}
```

- [ ] **Step 2: Register the test in the build and run it to verify it fails**

In `test/utils/meson.build`, add to `test_src`:
```
    'kiro_usage.cpp',
    '../../src/modules/kiro_usage.cpp',
```
Run: `ninja -C ~/dev/tools/waybar/build test/utils/utils_test`
Expected: FAIL — `parseWhoamiOutput` not declared (compile error in the test).

- [ ] **Step 3: Create `test/kiro_usage_internal.hpp`**

```cpp
#pragma once

#include <json/json.h>

#include <optional>
#include <string>
#include <utility>

// Test seam: declarations of the pure helpers in src/modules/kiro_usage.cpp so
// the unit tests link the real production definitions (not a copy).
namespace waybar::modules {
std::optional<std::string> parseWhoamiOutput(const std::string& raw);
std::optional<std::string> selectProfileArn(
    const Json::Value& profiles, const std::string& overrideName,
    const std::optional<std::pair<std::string, std::string>>& active);
}  // namespace waybar::modules
```

- [ ] **Step 4: Implement `parseWhoamiOutput` in `src/modules/kiro_usage.cpp`**

Inside `namespace waybar::modules` (not the anonymous namespace), before `parseCliOutput`:
- Split `raw` on `'\n'`. Find the line equal to `Profile:`. From the lines after it, take the last non-empty line; if it starts with `"arn:"`, return it as `std::string`. Otherwise `return std::nullopt` (including when no `Profile:` line exists).
- Trim trailing `\r` from lines (whoami output may be CRLF).

The declaration must match `test/kiro_usage_internal.hpp` exactly. Since it's now non-static, add its declaration to the class-adjacent area is unnecessary — the header serves tests; `kiro_usage.cpp` defines it.

- [ ] **Step 5: Run tests to verify they pass**

Run: `meson test -C ~/dev/tools/waybar/build utils`
Expected: PASS — the 4 new `[kiro][whoami]` cases plus all existing tests.

- [ ] **Step 6: Commit**

```bash
cd ~/dev/tools/waybar
git add test/kiro_usage_internal.hpp test/utils/kiro_usage.cpp test/utils/meson.build src/modules/kiro_usage.cpp
git commit -m "feat(kiro-usage): parse kiro-cli whoami profile ARN

Pure parseWhoamiOutput() extracts the active profile ARN from
\`kiro-cli whoami --format json\` output, with a test seam header so the
unit tests exercise the production definition.

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

### Task 2: `selectProfileArn` — override → active → first

**Files:**
- Modify: `src/modules/kiro_usage.cpp`
- Test: `test/utils/kiro_usage.cpp`

**Interfaces:**
- Consumes: nothing new.
- Produces: `std::optional<std::string> waybar::modules::selectProfileArn(const Json::Value& profiles, const std::string& overrideName, const std::optional<std::pair<std::string,std::string>>& active)` — where `active` is `{name, arn}` from whoami. Rules, in order:
  1. If `overrideName` non-empty: return the `arn` of the first entry whose `profileName == overrideName` OR `arn == overrideName`. No match → fall through (the caller warns).
  2. If `active` has a non-empty `second` (arn): return that arn if it appears in the list (`arn` match); else if `active->first` (name) non-empty, return the arn of the first entry with that `profileName`.
  3. Otherwise return the `arn` of `profiles[0]` — or `nullopt` if the array is empty or has no arn.

- [ ] **Step 1: Write the failing tests**

Append to `test/utils/kiro_usage.cpp`:
```cpp
#include <json/json.h>
using waybar::modules::selectProfileArn;

static Json::Value twoProfiles() {
  Json::Value arr(Json::arrayValue);
  Json::Value a(Json::objectValue);
  a["profileName"] = "BCSS-PDU-CNS-MCPUserON";
  a["arn"] = "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU";
  Json::Value b(Json::objectValue);
  b["profileName"] = "Ericsson-Global";
  b["arn"] = "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN";
  arr.append(a);
  arr.append(b);
  return arr;
}

TEST_CASE("select: active ARN wins over list order", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "",
                            std::make_optional(std::make_pair(
                                std::string("Ericsson-Global"),
                                std::string("arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN"))));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("select: active name matches when ARN absent from list", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "",
                            std::make_optional(std::make_pair(std::string("Ericsson-Global"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("select: override by name wins over active", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "BCSS-PDU-CNS-MCPUserON",
                            std::make_optional(std::make_pair(std::string("Ericsson-Global"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU");
}

TEST_CASE("select: override by ARN wins over active", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(),
                            "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU",
                            std::nullopt);
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU");
}

TEST_CASE("select: unmatched override falls through to active", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "NoSuchProfile",
                            std::make_optional(std::make_pair(std::string("Ericsson-Global"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:177603749556:profile/PRUXXENWUPMN");
}

TEST_CASE("select: no override, no active falls back to first", "[kiro][select]") {
  auto r = selectProfileArn(twoProfiles(), "", std::nullopt);
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:649419331989:profile/3VQ9QH3XVKEU");
}

TEST_CASE("select: single-profile list returns that profile for any active", "[kiro][select]") {
  Json::Value arr(Json::arrayValue);
  Json::Value only(Json::objectValue);
  only["profileName"] = "Solo";
  only["arn"] = "arn:aws:codewhisperer:eu-central-1:1:profile/SOLO";
  arr.append(only);
  auto r = selectProfileArn(arr, "",
                            std::make_optional(std::make_pair(std::string("Other"), std::string())));
  REQUIRE(r.has_value());
  CHECK(*r == "arn:aws:codewhisperer:eu-central-1:1:profile/SOLO");
}

TEST_CASE("select: empty profile list yields nullopt", "[kiro][select]") {
  CHECK_FALSE(selectProfileArn(Json::Value(Json::arrayValue), "", std::nullopt).has_value());
}
```

- [ ] **Step 2: Run to verify failure**

Run: `ninja -C ~/dev/tools/waybar/build test/utils/utils_test`
Expected: FAIL — `selectProfileArn` not declared.

- [ ] **Step 3: Implement `selectProfileArn` in `src/modules/kiro_usage.cpp`**

Signature exactly as in `test/kiro_usage_internal.hpp`. Body per the three rules in **Interfaces** above. Extract a small local lambda `arnOf(const Json::Value&)` returning `obj.get("arn","").asString()`.

- [ ] **Step 4: Run tests to verify they pass**

Run: `meson test -C ~/dev/tools/waybar/build utils`
Expected: PASS — all 8 new `[kiro][select]` cases plus existing.

- [ ] **Step 5: Commit**

```bash
cd ~/dev/tools/waybar
git add test/utils/kiro_usage.cpp src/modules/kiro_usage.cpp
git commit -m "feat(kiro-usage): select active/overridden profile ARN

selectProfileArn(): config override (name or ARN) first, then the
active kiro-cli profile (ARN then name), then the first profile —
preserving old single-profile behavior.

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

### Task 3: Wire `activeKiroProfile()` + `profile-name` config into `resolveProfileArn`

**Files:**
- Modify: `include/modules/kiro_usage.hpp`
- Modify: `src/modules/kiro_usage.cpp`

**Interfaces:**
- Consumes: `parseWhoamiOutput` (Task 1), `selectProfileArn` (Task 2), existing `runCmd`.
- Produces: `std::optional<std::pair<std::string,std::string>> waybar::KiroUsage::activeKiroProfile();` (returns `{name, arn}`; name may be empty) and member `std::string profileNameOverride_;` (from `config_["profile-name"]`, default empty).

- [ ] **Step 1: Declare the member and method in `include/modules/kiro_usage.hpp`**

In the private methods near `resolveProfileArn`, add:
```cpp
  std::optional<std::pair<std::string, std::string>> activeKiroProfile();  // {name, arn}
```
And near `gatewayKey_`:
```cpp
  std::string profileNameOverride_;  // "profile-name" config option
```

- [ ] **Step 2: Read the config option in the constructor**

In `KiroUsage::KiroUsage`, beside the `gateway-url`/`gateway-api-key` reads:
```cpp
  if (config_["profile-name"].isString()) profileNameOverride_ = config_["profile-name"].asString();
```

- [ ] **Step 3: Implement `activeKiroProfile()` in `src/modules/kiro_usage.cpp`**

```cpp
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
```

- [ ] **Step 4: Rewrite `resolveProfileArn` to use both**

Replace the current body (which short-circuits on `token.profileArn` and returns the first profile) with:
```cpp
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
```

- [ ] **Step 5: Build**

Run: `ninja -C ~/dev/tools/waybar/build`
Expected: builds clean; `utils_test` still green (`meson test -C build utils`).

- [ ] **Step 6: Commit**

```bash
cd ~/dev/tools/waybar
git add include/modules/kiro_usage.hpp src/modules/kiro_usage.cpp
git commit -m "feat(kiro-usage): pick active kiro-cli profile, profile-name override

resolveProfileArn now selects via selectProfileArn(override, active
whoami profile, first) instead of always taking the first profile, so
the bar follows the org's credit-pooling profile. New 'profile-name'
module option pins a specific profile (name or ARN).

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```

---

### Task 4: End-to-end: example config, install, restart, verify

**Files:**
- Modify: `~/.config/waybar/config.niri`

- [ ] **Step 1: Document `profile-name` in `config.niri` without breaking its JSON**

`config.niri` is strict JSON (no comments — `#`/`//` break `jsoncpp`). Do NOT add a comment line. Instead: leave the existing `"kiro-usage": { "interval": 300 }` block valid as-is — the `profile-name` option is documented in the spec, not in-file. (If you prefer an in-file hint, a `_comment` string key is the only JSON-safe way; not required.)

Verify: `python3 -c "import json; json.load(open('$HOME/.config/waybar/config.niri')); print('valid')"` → prints `valid`.

- [ ] **Step 2: Install and restart**

```bash
cp -f ~/dev/tools/waybar/build/waybar ~/.local/bin/waybar
```
Restart per Global Constraints (process restart, not SIGUSR2).

- [ ] **Step 3: Verify pooling is shown**

Wait one fetch cycle (or click the kiro pill to wake the module — `doAction("on-click")` calls `thread_.wake_up()`), then hover the pill:
- Tooltip `Plan:` row shows `KIRO CREDIT POOLING`.
- Credits ≈ `66 / 50000`.
- `grim /tmp/kiro-after.png`, crop the pill region, confirm it renders (min-width dot for ≈0.1%).

- [ ] **Step 4: Verify the override**

Add `"profile-name": "BCSS-PDU-CNS-MCPUserON"` to the `kiro-usage` block, send SIGUSR2 (config-only change), hover: `Plan:` row shows `KIRO PRO`, credits from the 1000-limit bucket. Remove the key, SIGUSR2 again, confirm back to `KIRO CREDIT POOLING`.

- [ ] **Step 5: Commit (source only; config lives outside the repo)**

```bash
cd ~/dev/tools/waybar
git add docs/superpowers/
git commit -m "docs(kiro-usage): active-profile design + plan

Co-Authored-By: Claude Code <noreply@anthropic.com>"
```
