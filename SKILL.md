---
name: cctl
description: Operate the installed cctl command-line application to inspect or change laptop power, fan, keyboard, display, battery, GPU, and TCC temperature settings.
---

# Use the cctl application

Command-use guide for the installed `cctl` CLI (5.0+; check `cctl --version` and `cctl --help`, defer to installed help on other builds).
`--am` stands for **Agent Mode** — specially created for AI agents (`cctl --am` prints this guide).

## Core agent rules

1. **Inspect first:** Run `cctl status --json` (or `cctl status`) before making changes so you have a baseline, and verify every change read-only afterwards.
2. **No `sudo` prefix:** When installed in `/usr/local/bin`, `cctl` uses its sudoers rule to elevate itself when needed (applies only to `/usr/local/bin/cctl`).
3. **`--am` scope:** Only `cctl` (`cctl --am`), `fancurve create --am`, and `editconf --am` take `--am`; all other subcommands are non-interactive unless noted below.
4. **Never guess thermals/power:** If a fan curve or custom profile request lacks required values, ask the user before creating anything.
5. **Safety & prompts:** Never bypass safety (`--nosafe`), skip confirmations (`--noconfirm`), or reboot unless the user explicitly asks. Explain expected impact for disruptive changes (fixed fan %, MUX switch, driver changes, snapshot restore), but execute explicitly requested changes directly without asking to re-confirm.
6. **Subcommand help:** To inspect options/usage for a command, run it with no arguments (for example `cctl rr`, `cctl scale`, `cctl set`, `cctl gov`, `cctl bat`) — bare subcommands print their help/current values by default (exception: bare `cctl webcam`, `cctl mic`, and `cctl fn` **toggle** state instead).

## Power profiles, EC modes, and TCC

- `cctl set` lists built-in and custom profiles; `cctl set <name> [--dry-run]` previews or applies one.
- `cctl gov` / `cctl epp` print current and supported values — use only reported values. `performance` governor locks EPP to `performance`; `balanced` and `powersave` scale via EPP.
- `cctl turbo on|off` controls CPU Turbo. `cctl rapl <pl1> <pl2>` sets CPU power limits (EC may still enforce lower limits).
- EC profile codes are embedded-controller firmware modes, not Linux governor/EPP:

| EC code | Mode | Default PL1 | Default PL2 | GPU cap | Built-in mapping |
| ---: | --- | ---: | ---: | ---: | --- |
| `0` | Silent | 15 W | 30 W | 70 W | `silent` |
| `1` | Power saving | 15 W | 30 W | 70 W | `powersave` |
| `2` | High performance | 90 W | 115 W | 100 W | `max` |
| `3` | Standard | 45 W | 115 W | 70 W | `cpuperf`, `balanced` |

- **EC quirks & state detection:**
  - EC codes `2` and `3` trigger fan-auto safety (`--nosafe` skips only on explicit request).
  - There is no separate GPU-wattage command: use EC `2` (`cctl set max`, or custom profile with EC `2` and `skip` elsewhere) for the 100 W GPU cap; confirm if ambiguous since EC `2` also changes PL1/PL2/TCC and enables fan safety. NVIDIA clock commands cap clocks, not wattage.
  - `cctl` reads EC code from the `tuxedo_io` cache (or `/run/cctl/mode` self-record when a non-custom or official driver lacks the cache ioctl) — both reflect the last profile written, not direct EC hardware reads.
  - On fresh boot, hardware defaults to EC `3` (Standard) while the `tuxedo_io` cache returns `-1` until a profile is written; on driver reinstallation/module reload, the cache also clears to `-1`, while the EC keeps whatever mode was active. In both cases, `status` shows Mode `EC default` / EC Code `unknown (fresh boot: tuxedo_io cache cleared)`, and snapshots save `ec_profile_code=skip`.
- **TCC (`cctl tcc` / `cctl tcc <target_c>`):**
  - Intel sysfs `tcc_offset_degree_celsius` only (bare `cctl tcc` is safe anywhere).
  - Pass desired **max CPU temp °C (`37-100`)**, **not** the offset — `cctl` writes offset `100 - target_c` (e.g. `85` writes `15`).
  - Recommended range is `55-90 °C`; `<55` (instability risk) and `91-100` (overheat risk) still apply with a warning (including in custom profiles and snapshot restores).
  - Writing an EC code resets firmware TCC offset, so custom profiles and snapshot restores apply TCC **after** EC code (and after fan curve on restore). TCC offset is **never** used to infer EC code.

## Custom profiles (`editconf --am`)

`editconf` is interactive without `--am`; print rules with `cctl editconf --am`.

```sh
cctl editconf --am --create <name> <ec> <turbo> <gov> <epp> <pl1> <pl2> <refresh> <tcc>
cctl editconf --am --delete <name>
```

- Use `skip` for unchanged fields (legacy 8-field form omits `<tcc>` and stores `skip`).
- `--create` appends and fails on duplicates. To edit non-interactively: preview with `cctl set <name> --dry-run`, delete with `--delete`, then recreate with `--create`. Invalid input prints `Invalid custom profile: line N: <reason>` and saves nothing.
- Row format (5, 7, 8, or 9 whitespace-separated fields): `name ec_code turbo governor epp [pl1_watts pl2_watts [refresh_rate [tcc_target_c]]]`
  - `name`: 1–31 chars `[A-Za-z0-9_-]`, unique, not built-in (max 32 profiles).
  - `ec_code`: `0-3` or `skip`; `turbo`: `0`/`1` or `skip`; `governor`/`epp`: valid values or `skip`.
  - `pl1_watts`: `1-45` W (`1-90` W when EC is `2` or `skip`); `pl2_watts`: `1-115` W and `> pl1_watts` (or `skip`).
  - `refresh_rate`: `lowest`, `highest`, rate (e.g. `165`), or `skip`. Numeric rates not matching `xrandr` modes resolve to the nearest supported internal-panel rate at save time and store the resolved value (e.g. `40.00`).
  - `tcc_target_c`: `37-100` °C max CPU temp (not offset) or `skip` (pad earlier unused fields with `skip`).
- Stored in `/var/lib/cctl/profiles.conf` (legacy `/etc/cctl/profiles.conf` is ignored).

## Fan control and curves

- Ordinary: `cctl fan auto`, `cctl fan max`.
- Experimental fixed duty (hidden until `cctl options experimental-fan on`; ignores temperature — stop active curves first, use only on explicit request): `cctl fan silent [--nosafe]`, `cctl fan <pct> --nosafe`, `cctl fan cpu|gpu <pct> --nosafe`, `cctl fan cpu|gpu auto` (`25-100%`). Turning experimental mode off restores EC auto unless a curve is running.
- Fan curves (`fanc` alias; subcommand aliases `c`, `v`, `s`, `st`, `e`):
  - `cctl fancurve` (list + active), `view <name>`, `start|s <name>`, `stop|st`, `del <name> [--noconfirm]` (must be inactive).
  - `cctl fancurve create` and `edit` are interactive; for agents use `cctl fancurve create [--am] <name> <points> <hysteresis> <ms> <temp1> <fan1> ...` (`cctl fancurve create --am` prints rules). Bounds: `2-16` points, strictly increasing temps `0-95`, fan `25-100` (`a`/`auto` on last point only), hysteresis `0-20`, interval `250-60000` ms. Invalid input prints `Invalid fan curve: <reason>`. To edit non-interactively: `view` -> `del --noconfirm` -> `create --am`.
  - Curves own both fans while active, do not auto-start at boot (snapshots can restore one), and must be stopped before manual fan duty or `drivers-manage`.
  - `timeout 5s cctl fancurve log` (continuous monitor; exit `124` is expected).

## Monitoring and status

- `cctl status [--json]` (`--json` includes `tcc_offset_c` and `tcc_target_c`, null if unavailable).
- `cctl cpumon --json` / `cctl gpumon --json` print one sample.
- `timeout 3s cctl cpumon --live [--interval SEC]` (default `0.5`) and `timeout 3s cctl gpumon --live` stream JSON indefinitely (`--live` implies `--json`); always bound with `timeout` (exit `124` expected).
- `gpumon` returns limited NVIDIA telemetry while the dGPU sleeps; do not wake it solely to sample unless asked.

## Snapshots

```sh
cctl snap | snap save <name> | snap view <name> | snap restore <name> [--dry-run] [--nosafe] | snap delete <name> [--noconfirm]
```

- Names: `[A-Za-z0-9_-]`, max 64 chars. Saves active curve config (not manual fixed duty) and live TCC target (`skip` for pre-TCC snapshots).
- Restore order: sets fans AUTO (unless `--nosafe`) -> applies settings -> applies curve (replaces active curve, or stops active curve if snapshot had none) -> applies TCC **last**.
- `--mask <fields>` (`save` records masked fields as skipped; `restore` leaves them unchanged):
  `nvidia_clock nvidia_memclock ec_code turbo gov epp pl1 pl2 tcc webcam mic rr scale bat kbe kbc kbb fn_lock fancurve`
  (`bat` masks mode + thresholds; `fancurve` omits/leaves curve unchanged; `--mask nosafe` is deprecated for `--nosafe`).

## Display, MUX, battery, privacy, keyboard, GPU

- **Display (X11; may be unavailable on Wayland):** `cctl rr [rate|toggle] [--2]` (matches closest supported rate); `cctl scale <factor|WxH|off>`. **Never run `cctl rr` and `cctl scale` in parallel** — X11 mode races silently lose one edit. Run sequentially and verify with `status` or `rr`.
- **MUX:** `cctl mux`, `cctl mux switch [--noconfirm]` stages mode in firmware for next reboot (does not switch live; do not reboot unless asked).
- **Battery:** `cctl bat`, `cctl bat <start> <stop>` (Custom mode thresholds), `cctl bat standard` (disables threshold limiting, charges full).
- **Privacy / Fn:** Bare `cctl webcam`, `cctl mic`, `cctl fn` **toggle**; pass explicit `on|off` or `lock|unlock`. Inspect via `cctl status`.
- **Keyboard:** `cctl kbc [color|#hex]`, `cctl kbb <0-100>`, `cctl kbe [effect|stop]`, `cctl kbn flash|pulse|sos <color> [1-20]`, `cctl kbn police [<c1> <c2> [1-20]]` (run `cctl kbc`/`kbe`/`--help` for supported presets/effects).
- **NVIDIA (build/hardware gated):** `cctl nvidia clock|memclock ...`; experimental builds also expose `nvidia on|off|load|loadgame|unload|status` (check `cctl --help`).

## Preferences, drivers, install, and owned files

- `cctl options`: view or set `streamtext <on|off>`, `default <help|status>`, `experimental-fan <on|off>`. Change only what the user requests.
- `cctl drivers-manage`: stop active fan curves first; report module-in-use or reboot notices.
- `cctl install [--force] [--noconfirm]` / `cctl uninstall`: only on explicit request (`--noconfirm` sets passwordless sudo for current user).
- **Do not edit internal files manually** (read-only diagnosis only):
  - `/var/lib/cctl/`: `profiles.conf`, `settings`, `fancurves/*.json`, `snapshots/*.conf` (0644), `drivers.tar.gz`.
  - `/run/` (cleared on boot): `cctl/mode` (NVIDIA clock locks + fallback `ec_code`), `cctl_curve.state|.lock|.fifo`, `cctl_kbe.state|.lock`.
