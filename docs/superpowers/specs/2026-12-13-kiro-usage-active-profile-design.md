# kiro-usage: active-profile selection + pooling support — design

Date: 2026-12-13
Repo: `~/dev/tools/waybar` (personal fork)
Module: `src/modules/kiro_usage.{cpp,hpp}`

## Intent / why

The org migrated the user's account from a standalone personal profile
(`KIRO PRO`, 1000 credits) to a credit-pooling profile
(`KIRO CREDIT POOLING`, 50000 shared credits). The bar still shows the
old profile because `resolveProfileArn()` picks the **first** profile
from `List-Available-Profiles`, and the leftover standalone profile is
listed first (verified against the live API 2026-12-13: profile[0] =
`Q_DEVELOPER_STANDALONE_PRO`/`KIRO PRO`/1000, profile[1] =
`CREDIT_POOL`/`KIRO CREDIT POOLING`/50000).

The pooling usage JSON is otherwise identical (one `resourceType:CREDIT`
bucket, same fields), so no new data model is needed — only correct
profile **selection**.

## Decision (user)

Default: track the profile **kiro-cli is actively using**. Overridable
via a waybar config parameter.

## Approach

Profile selection in `resolveProfileArn()`, in priority order:

1. **Config override** — new module option `"profile-name"`: exact match
   against a profile's `profileName` *or* its ARN from
   `List-Available-Profiles`. No match → warn once per fetch and fall
   through to (2).
2. **Active kiro-cli profile** — run `kiro-cli whoami --format json`
   (bounded, 10 s; measured ~0.65 s), parse the `Profile:` section:
   the ARN (`arn:aws:codewhisperer:...:profile/...`) and the profile
   name line. Match list entries by ARN first, then name.
3. **First profile** — the existing behavior, kept as the last resort
   (kiro-cli missing / whoami fails / output unparseable).

The `token.profileArn` shortcut cache is no longer honored for
selection (it would freeze the choice and defeat "follow the active
profile"); resolution happens per fetch cycle (interval ≥ 5 min, so one
extra 0.65 s local call is negligible). The field itself stays
(`refreshToken` still populates it).

Display: unchanged. The pill shows the percentage (65.93/50000 ≈ 0.1%
renders as the minimum dot), and the existing `Plan:` tooltip row shows
`KIRO CREDIT POOLING`. Overages stay `—` (disabled on pooling).

## Parts

- **Testable core (pure functions, new `test/utils/kiro_usage.cpp`):**
  - `parseWhoamiOutput(const std::string&) -> std::optional<{name,arn}>`
    — parses the two-part `whoami --format json` output (JSON line +
    `Profile:` block).
  - `selectProfileArn(profiles, overrideName, active) ->
    std::optional<std::string>` — takes the parsed
    `List-Available-Profiles` array + override + active profile, returns
    the chosen ARN (rules 1→2→3 above).
- **Wiring (not unit-testable, live only):** `activeKiroProfile()`
  (runCmd whoami), `resolveProfileArn()` rewritten around the two pure
  functions, `profileNameOverride_` from `config_["profile-name"]`.
- **Config doc:** one comment in `config.niri` under `kiro-usage`
  showing the optional key.

## Goals / non-goals

- Goals: bar follows the active profile (pooling today, whatever kiro-cli
  switches to tomorrow); explicit pin via `profile-name` works; old
  single-profile accounts behave exactly as before.
- Non-goals: no new pooling-specific widgets/fields, no changes to the
  dead CLI-report path (`parseCliOutput` already handles the pooling
  text), no GNOME-extension sync.
- Anti-goals: must not break single-profile accounts (no whoami match →
  first-profile fallback = today's behavior); must not add unbounded
  subprocess calls (whoami is 10 s-bounded like the rest).

## Constraints

- Build: `ninja -C ~/dev/tools/waybar/build`; install `cp -f build/waybar
  ~/.local/bin/waybar`; restart bar per the established recipe (SIGUSR2
  does NOT pick up code changes — it only re-reads config).
- Tests: `meson test -C build utils` (Catch2, installed headers v3).
- kiro-cli on PATH is an agent wrapper; only `whoami --format json` is
  headless-usable. `/usage` via `chat` does not work — do not "fix" that
  path.

## Verification

1. Unit: `parseWhoamiOutput` on the real captured output shape (name +
   ARN, missing sections, junk); `selectProfileArn` on the real two-
   profile list (override wins, active ARN match, active name match,
   no-whoami → first, single-profile → itself).
2. Live: restart bar, wait one fetch cycle (~≤5 min; force a click to
   wake the module), tooltip shows `Plan: KIRO CREDIT POOLING`, credits
   ≈ 66 / 50000, `grim` crop of the pill shows the minimum dot.
3. Override: set `"profile-name": "BCSS-PDU-CNS-MCPUserON"`, reload
   (SIGUSR2 is enough — config only), tooltip shows `Plan: KIRO PRO`
   with 1000-limit credits. Remove the key, reload, back to pooling.
