# AGENTS.md

Guidance for AI coding agents working on this repository. Assumes no prior
knowledge of the project.

## Project overview

**btc-cyd-v2** is firmware for a 24/7 BTC/USDT ticker, clock, and candlestick
dashboard running on the CYD ("Cheap Yellow Display") board
**ESP32-2432S028R**: ESP32-D0WD-V3, 4MB flash, 320x240 ILI9341 TFT, XPT2046
resistive touch, connected via USB serial at `/dev/cu.usbserial-110`.

What it does:

- Polls BTC/USDT price + 24h change from a user-selectable, user-extensible
  keyless JSON price source (`sources.h`; Binance by default, Kraken
  pre-seeded as a second option) at a configurable cadence (default 1s). A
  "Configure sources" web app (`net_config.h/.cpp`), reached from the Price
  source picker, lets a laptop on the same LAN add/edit/reorder/remove/test
  further keyless HTTPS JSON APIs.
- Assembles up to 288 candles (default 5m = 24h) in a RAM ring and persists
  them in a LittleFS flash "mini-database" (`/candles.bin`) that survives
  reboots and power loss; backfills from `/api/v3/klines` on boot and repairs
  gaps after reconnects.
- Navigation is an iPad-style home screen (`Page::HOME`, the default landing
  page): a 4-column x 3-row grid of square app tiles, populated left-to-right/
  top-to-bottom with BTC TICKER, CLOCK, Settings, Weather (remaining slots
  stay empty for future apps). Tapping a tile launches that app; holding
  anywhere for 3s (`LONG_PRESS_MS`) jumps straight back to HOME the instant
  the hold crosses the threshold (finger still down) — the *only* way out of
  an app, by design (no in-app back/close controls). The last app you were
  in (HOME, BTC TICKER, CLOCK, or Weather) is restored on the next boot.
- BTC TICKER shows big price, candlestick chart, and device stats. CLOCK is a
  full-screen ambient clock (split analog+24h digital, or analog/digital
  only — cycle by whole-screen tap). Settings is a touch-driven list that
  configures brightness, 180° flip, price/candle intervals, time range,
  chart style (Red/Green, Black/White, Line), night mode (red-only UI at a
  dimmed backlight 23:00-08:00, plus manual force-on; the dim level is its
  own "Night brightness" setting — 1/10/20/30%), and night shift (warmer
  colors via blue-channel reduction — manual Off/Mild/Strong, no schedule;
  distinct from the red-only night mode); a "Forget Wi-Fi network"
  row under GLOBAL clears any stored Wi-Fi credentials and puts
  the device into a SoftAP + captive-portal setup mode ("Find Access Mode")
  so a phone can submit a new network without a reflash. Weather shows
  current conditions + today's hi/lo (top), the next 6 hours (middle strip),
  and a 5-day forecast as rows with an iOS-widget-style temperature range bar
  (bottom), for a fixed location (`WEATHER_LAT`/`WEATHER_LON`/`WEATHER_CITY`
  in `config.h` — no on-device location picker) via Open-Meteo's keyless
  public forecast API, polled every 10 minutes.
- 24/7 robustness: job scheduler with exponential backoff, WiFi supervisor
  (re-`begin()` after 60s down, `esp_restart()` after 10min), daily 4AM
  restart, heap logging every 60s.

The repo also contains **`simulator.html`**, a self-contained browser-based
simulator of the device: it mirrors the firmware's logic and constants in
JavaScript, emulates the LovyanGFX display on a canvas, fetches live Binance
data, persists settings/candles in `localStorage`, and offers diagnostics
(WiFi/API toggles, LittleFS sector corruption, DB wipe, serial log console).
Open it directly in any modern browser — no build step.

## Tech stack

- **Language/framework**: Arduino framework on ESP32 (C++), plain
  `.ino`/`.h`/`.cpp` sketch — **arduino-cli**, not PlatformIO.
- **Required toolchain/libs** (already expected installed):
  `arduino-cli`, esp32 core **3.3.10**, LovyanGFX **1.2.25**, ArduinoJson
  **7.4.3**. WiFi, HTTPClient, WiFiClientSecure (mbedTLS), LittleFS, and
  Preferences come with the esp32 core.
- **FQBN**: `esp32:esp32:esp32:PartitionScheme=huge_app,UploadSpeed=115200`.
  The `huge_app` partition scheme (3MB app / 1MB FS) is mandatory — WiFi +
  TLS + LovyanGFX exceed the default 1.2MB app slot.
- **Simulator**: single-file vanilla HTML/CSS/JS, no dependencies except
  Google Fonts and the live Binance API.

## Build, flash, run

```sh
# one-time: create WiFi config (gitignored)
cp firmware/btc_ticker/config.example.h firmware/btc_ticker/config.h
# edit config.h with your WiFi SSID/password

make build     # arduino-cli compile
make flash     # compile + upload to /dev/cu.usbserial-110
make monitor   # serial monitor @ 115200
make clean     # remove arduino-cli's build cache for this sketch
```

All Make targets wrap `arduino-cli`; the FQBN, port, and baud live at the top
of the `Makefile`.

`arduino-cli` does not build inside the sketch directory — it caches per sketch
path under `~/Library/Caches/arduino/sketches/<HASH>` and reuses the generated
`.ino.cpp` there while the sketch is unchanged, so a build that failed during
prototype generation keeps failing identically until that directory is cleared.
`make clean` asks `arduino-cli` for its `build.path` and removes exactly that,
rather than assuming a location.

## Repository layout

```
Makefile                   # build / flash / monitor / clean (arduino-cli)
README.md                  # quickstart
plan.md                    # original design doc (design rationale, verification plan)
future-plan.md             # idea catalog for future features (not approved work)
CLAUDE.md                  # UI conventions (also covered below)
simulator.html             # browser hardware simulator (single file)
firmware/btc_ticker/       # the arduino-cli sketch (dir name == sketch name)
├── btc_ticker.ino         # LGFX display/touch class, sprite, setup()/loop(),
│                          #   job scheduler (round-robin + exp backoff), backfill/
│                          #   gap-repair, WiFi supervisor, daily restart, heap log,
│                          #   touch (tap/drag), page state (dashboard /
│                          #   settings / picker / confirm), night-mode logic
├── pins.h                 # CYD pin mapping (see hardware notes below)
├── config.example.h       # template; copy to config.h (gitignored, WiFi creds)
├── candles.h/.cpp         # CandleRec, candleRing[288], forming candle,
│                          #   assembly/close, gap detection
├── store.h/.cpp           # LittleFS ring-file persistence (/candles.bin)
├── net_http.h/.cpp        # one-shot HTTP/1.0 GET helper (unchunked)
├── net_price.h/.cpp       # persistent keep-alive TLS session for price polls
├── net_klines.h/.cpp      # streaming klines parser (no payload buffering)
├── net_weather.h/.cpp     # one-shot Open-Meteo fetch (keyless),
│                          #   ArduinoJson-filtered stream parse
├── sources.h/.cpp         # price source registry (Binance/Kraken/custom),
│                          #   NVS blob persistence, generic dotted-JSON-path
│                          #   lookup shared with net_price.cpp/net_config.cpp
├── net_config.h/.cpp      # LAN web app (WebServer on the existing STA
│                          #   connection) for configuring price sources
├── settings.h/.cpp        # settings model, NVS persistence, option pickers
├── wifi_creds.h/.cpp      # NVS-backed Wi-Fi credentials (separate "wifi"
│                          #   namespace), fallback to config.h when empty
├── wifi_portal.h/.cpp     # SoftAP + captive portal for phone-driven Wi-Fi
│                          #   re-provisioning ("Forget Wi-Fi network")
└── ui.h/.cpp              # all drawing: dashboard, grouped settings list,
                           #   option pickers, confirm dialog, Wi-Fi setup
                           #   page, night mode
```

## Module notes and key designs

- **Candle engine** (`candles.*`): `CandleRec` is a 20-byte packed struct
  `{openEpoch, o, h, l, c}`. The ring slot is a pure function of time:
  `slot = (openEpoch / candleSeconds) % MAX_CANDLES` (`MAX_CANDLES = 288`),
  so out-of-order backfill writes are harmless. `candlesTick(price)` runs
  every loop pass and closes candles on bucket boundaries even while WiFi is
  down. Candle width (`candleSeconds`) is runtime-configurable; changing it
  must go through `candlesReset()` (slot math changes, ring + flash wiped).
- **Flash store** (`store.*`): `/candles.bin` = 8-byte header
  `{magic 'CND1', intervalSec}` + 288 fixed-size records. On load every
  record is validated (epoch alignment, recency, OHLC consistency, sane
  price range); invalid records become gaps, which backfill then repairs.
  LittleFS is mounted with `formatOnFail`.
- **Networking** (`net_*`): two deliberate strategies. Price polling keeps
  ONE persistent HTTP/1.1 keep-alive TLS session (a fresh handshake per 1Hz
  poll is too expensive); never call `useHTTP10()` there — it kills
  keep-alive. One-shot fetches (klines, weather) use `net_http`'s HTTP/1.0
  helper so the body is unchunked and can be stream-parsed. The klines parser
  is a bracket-depth scanner that extracts fields off the TLS stream with
  zero buffering (the payload is ~90KB at limit=288). `net_weather.cpp`
  fetches Open-Meteo's forecast API (keyless; fixed lat/lon from `config.h`,
  no location picker) and stream-parses it with an ArduinoJson filter (keeps
  only current/hourly/daily fields the UI draws) rather than buffering the
  full payload; `jobWeather()` in the .ino calls `fetchPriceRelease()` first,
  same as backfill, so only one TLS session is ever open. Open-Meteo reports
  WMO weather codes, not OWM-style condition ids — `wmoToCond()` translates
  them into the ranges `drawWeatherIcon()` (ui.cpp) switches on, keeping the
  drawing code provider-agnostic.
- **Price sources** (`sources.*`, `net_config.*`): live price no longer
  comes from a hardcoded Binance URL — `SourceCfg` (sources.h) pairs a
  keyless HTTPS GET URL with dotted JSON paths (`jsonPath()`, shared by
  `net_price.cpp`'s poll and `net_config.cpp`'s `/api/test`) naming where
  price/change%/high/low/open live in that API's response, so one struct and
  parser describe every exchange's shape — flat objects (Binance, MEXC),
  arrays wrapped in an object (Kraken by pair name, Bybit's `result.list`,
  Bitget's `data`), and a bare top-level array (Gate.io, hence its paths'
  leading `"0."`). Eight sources ship by default (Binance, Kraken, Bybit,
  Bitget, MEXC, Gate.io, Bitstamp, Coinbase Pro); the first six are all
  BTC/USDT spot, while Bitstamp and Coinbase Pro are BTC/**USD** (fiat, not
  a stablecoin pair — tracks within a few bps, immaterial for a dashboard
  but a real instrument difference). Several exchanges report their
  24h change as a raw **fraction** rather than a percent despite a
  Binance-alike field name (MEXC's `priceChangePercent`, Bybit's
  `price24hPcnt`, Bitget's `change24h`) — those sources leave `pChange`
  empty and set `pOpen` instead so `net_price.cpp` derives a correct percent
  from `(price/open - 1) * 100`, same as Kraken (and, for the same
  no-ready-made-percent reason, Coinbase Pro — whose `/stats` endpoint is
  used instead of `/ticker` since only `/stats` has open/high/low/last in
  one response). Candle backfill
  (`net_klines.cpp`) is **deliberately Binance-only** regardless of the
  selected price source — `/api/v3/klines` is a Binance-specific endpoint,
  unrelated to the generic ticker model. The list persists as a single NVS
  blob (`"s.srcs"` in the `"ticker"` namespace) rather than settings.cpp's
  per-field scalar keys, since it's variable-count/variable-content
  (`SRC_MAX = 24` — a single `nvs_set_blob()` value supports far more than
  `nvs_set_str()`'s separate, much smaller 4000-byte cap, so the ~10.1KB
  worst-case blob comfortably fits the "nvs" partition's ~15.6KB ceiling);
  validation on load is whole-record accept-or-reseed (mirrors `store.cpp`'s
  candle-record discipline, not `settingsLoad()`'s per-field clamp).
  Separately, `sourcesLoad()` also merges any built-in default missing from
  an otherwise-valid saved list (matched by `url`, so a device already
  provisioned before a new default was added — e.g. Bitstamp/Coinbase Pro —
  still picks it up on the next boot, without disturbing the user's own
  entries/active selection) and re-persists immediately if it changed
  anything. The
  Settings page's "Price source" row (`ROW_SOURCE`) opens a picker whose
  option list scrolls once it outgrows the screen (fixed-height rows, unlike
  every other picker here, which shrinks its small fixed option count to
  fit one screen) — its bottom row, "Configure sources...", is pinned
  outside the scroll area so it's reachable in one tap regardless of list
  length, and starts `net_config.cpp`'s `WebServer` on the
  board's *existing* STA connection (no SoftAP, no reboot, unlike
  `wifi_portal.*`) — `Page::PRICE_CFG` shows the resulting LAN URL and pauses
  the normal price/weather/backfill jobs for the duration (same
  `loop()`-short-circuit shape as `Page::WIFI_SETUP`), freeing the TLS-session
  heap for the config page's own connections. Saving there validates the
  whole submitted list before persisting anything (never overwrite a good
  list with a bad one) and calls `fetchPriceRelease()` so the next price poll
  hits the new active source immediately, no reboot required.
- **Heap discipline** (tight heap, important): only one TLS session at a
  time — each mbedTLS session holds ~45KB, so `fetchPriceRelease()` is
  called before a klines backfill (and after price polls when the interval
  is >= 60s). The backfill staging buffer is `malloc`'d (heap-transient),
  not stack — the loop task has only an 8KB stack.
- **Display**: full-frame 320x240 sprite in **4-bit palette** mode
  (38,400 bytes vs 153,600 at 16-bit), allocated **before** `WiFi.begin()`
  so the block is contiguous; falls back to drawing directly to the panel if
  allocation fails. The UI is restricted to the 15 colors in `COL_BASE`
  (`ui.cpp`) so palette output matches RGB565 pixel-for-pixel (a 4-bit
  palette holds 16 entries — don't exceed that); `uiUsePalette()` remaps
  all `COL_*` constants to palette indices. Night mode swaps the palette
  to red-only luminance values; night shift (`uiSetNightShift()`) swaps it to
  blue-reduced "warm" variants instead (`warm()` in `ui.cpp`, Mild = blue
  x35% + green x95%, Strong = blue x20% + green x85%). Both funnel through the
  same `applyColors()` swap, resolved by `resolveColors()` with precedence
  red-only night mode > night shift > normal (red-only already has no blue);
  the feed-pulse dot's per-pixel direct-to-panel path uses the matching
  `resolveColor()` helper so the two can't drift.
- **Settings** (`settings.*`): `gSettings` persisted field-by-field in NVS
  Preferences (namespace `"ticker"`, keys `s.*`), loaded with clamping. Every
  row's field/label-array/option-count/NVS-key/default lives in one
  `ROW_META[ROW_COUNT]` table (`settings.cpp`, keyed by `uint8_t Settings::*`
  member pointers) — `settingsValueLabel()`/`settingsOptionCount()`/
  `settingsOptionLabel()`/`settingsOptionIndex()`/`settingsSet()`/
  `settingsLoad()`/`settingsSaveRow()` are all table lookups/loops over it,
  not per-row switches. `settingsSet()` returns a bitmask of changed rows and
  auto-adjusts invalid candle-size x range combos that would exceed
  `MAX_CANDLES`; the caller persists the changed rows and applies side
  effects (`applySettingChange` in the .ino). `ROW_SOURCE` is the one row
  whose value/options come from `sources.cpp`'s registry instead of a
  `Settings` field (null `ROW_META` entry, like the action-only
  `ROW_FORGET_AP`, but special-cased in the accessors since it does have a
  value/options) — see the Price sources note above. The settings UI (`ui.cpp`)
  groups rows under section headers via the `SET_ITEMS` visual model
  (independent of the `ROW_*` enum order); binary rows (On/Off) toggle in
  place without opening the picker, and changing the candle size goes
  through a full-screen confirmation page first because it wipes the candle
  DB. Extending the settings page is the intended cheap extension point —
  add a row enum, a label array, one `ROW_META` entry, and a `SET_ITEMS`
  entry (mirror the same row in `simulator.html`'s own `ROW_META`, which
  uses a field-name string instead of a member pointer).
- **Wi-Fi re-provisioning** (`wifi_creds.*`, `wifi_portal.*`): credentials
  are normally compiled into `config.h`, but `wifi_creds.*` can override that
  from a separate NVS namespace (`"wifi"`, distinct from the `"ticker"`
  settings namespace). Tapping "Forget Wi-Fi network" → CONFIRM clears that
  NVS store, tears down STA, and brings up an open SoftAP
  (`WIFI_PORTAL_SSID`) with a `WebServer`/`DNSServer` captive portal at
  `192.168.4.1` (`Page::WIFI_SETUP`, its own `loop()` short-circuit that
  skips the normal 24/7 job logic — there's no internet in AP mode). The
  key safety property: an aborted setup (Cancel, or power-cycle) leaves no
  NVS credentials, so the *next* boot falls back to `config.h` automatically
  — Forget Wi-Fi network can never hard-lock the device out of every
  network. Only a completed form submission (`POST /save`) writes new NVS
  credentials and reboots onto them.
- **Single-threaded model**: everything runs on the Arduino `loop()` task —
  no locking anywhere; `ui.cpp` reads the candle ring directly between
  mutations. Keep it that way. `loop()` also computes the footer CPU% as an
  EMA of busy time.
- **Simulator parity**: `simulator.html` duplicates firmware constants
  (colors, layout, option tables, timing) and logic in JS. **Any UI or
  settings change in the firmware must be mirrored in `simulator.html`.**
  Exception: laptop-facing web pages served over the board's own HTTP
  server (`net_config.cpp`'s config page, `wifi_portal.cpp`'s captive-portal
  form) have no simulator equivalent — they run entirely off-device in a
  browser the simulator can't stand in for, so only the *on-device* screens
  that lead into/out of them (the picker, `Page::PRICE_CFG`'s "open this
  URL" info screen) need mirroring.

## Code style and conventions

- Language of code, comments, and docs: **English**.
- **Full-width layout**: layout boundaries stop at `CONTENT_RIGHT` (`SCREEN_W`, 320px) with no right-edge padding. Right-aligned text, separator lines, and borders extend to the screen edge. See `ui.cpp` (`drawStatusBar`, `drawChart`, `uiRenderSettings`, `uiDrawTouchFlash`).
- Comment style: dense header comments on every public function explaining
  *why* (hardware gotchas, heap budgets, design rationale), not just what.
  Match this when editing — future maintainers rely on these notes.
- Indentation is inconsistent by history: `btc_ticker.ino` and
  `candles.cpp` use a flush-left-in-block style inherited from a
  donor project, while `store.cpp`, `settings.cpp`, `ui.cpp`, and the
  `net_*` files use normal 2-space indentation. Match the file you're
  editing; don't reformat wholesale.
- Settings page layout lives in `ui.h`/`ui.cpp` and is shared with touch
  hit-testing (`btc_ticker.ino`) so it can't drift: title/confirm constants
  (`UI_SET_TITLE_H`, `UI_CONFIRM_*`) plus the geometry helpers
  `uiSettingsItemAt()`, `uiSettingsMaxScroll()`, and `uiPickerOptionAt()`.
  Never duplicate that math in the .ino. The HOME launcher's tile grid
  follows the same pattern: `UI_HOME_*` constants in `ui.h` plus
  `uiHomeTileAt()` shared between `uiRenderHome()` and tap-routing.
- Hardware notes baked into the code: the XPT2046 touch controller is NOT on
  the display's SPI bus (dedicated pins, see `pins.h`); the touch calibration
  in the .ino intentionally swaps `y_min/y_max` to un-mirror screen X at
  rotation=1 — don't "fix" it without testing on-device.
- Make minimal, scoped changes; keep the 24/7 robustness story (backoff,
  supervisors, flash DB) intact when touching main-loop code.

## Testing and verification

There is **no automated test suite**. Verification is:

1. `make build` — must compile cleanly; watch flash usage vs the 3MB
   `huge_app` slot.
2. `make flash && make monitor` — expected serial output: FS mount, ring
   load count, WiFi IP, NTP sync, `backfill: N candles`, `splash: exit after
   Nms (data ready)` when the boot splash hands over to the dashboard (a
   `(timeout)` reason there means the price or backfill never landed), 1Hz
   price lines, candle closes at bucket boundaries, heap log every 60s.
3. `simulator.html` in a browser — iterate on UI/settings changes without
   hardware; use its diagnostics panel to exercise corruption/wipe/offline
   paths.
4. On-device robustness checks when touching networking/persistence: pull
   router power (expect backoff + red WiFi dot, gap re-backfill on
   reconnect), power-cycle the board (chart restores from flash, then
   reconciles via backfill).

## Security considerations

- `firmware/btc_ticker/config.h` contains WiFi credentials and is
  **gitignored — never commit it**. Only `config.example.h` (placeholders)
  is versioned.
- All market data comes from **keyless public REST APIs** (Binance/Kraken
  by default; any user-added price source must be keyless too, enforced at
  validation — see `sources.cpp`'s `sourcesValidateOne()`), and weather from
  Open-Meteo's (also keyless) — no API keys exist or should be added
  anywhere in this codebase. (`plan.md` explicitly warns against copying a
  hardcoded CMC API key from a reference project.)
- TLS certificate verification is disabled (`tls.setInsecure()`) in
  `net_http.cpp`/`net_price.cpp`/`net_config.cpp`'s `/api/test` — a
  deliberate v1 tradeoff for a read-only price ticker; flagged in code
  comments if that ever changes.
- The Wi-Fi setup portal (`wifi_portal.cpp`) is an **open SoftAP** (no
  password) — chosen so a phone can join with one tap. It's only up while
  the device is deliberately in setup mode, on premises the owner controls.
  The price-source config page (`net_config.cpp`) is the same tradeoff class
  on the board's *existing* Wi-Fi instead of a SoftAP: no auth, LAN-only,
  only up while the device is deliberately in `Page::PRICE_CFG`. Both
  require someone to already be on the owner's network or physically
  holding the device to trigger.
- Only `https://` URLs are accepted for price sources (`sourcesValidateOne()`
  rejects anything else) — a `http://` source would leak the fact that this
  device polls it, and its response, to anyone on-path.
- NVS settings, the price-source blob, and the LittleFS candle DB are all
  validated on load (corrupted flash or NVS must not crash or poison the
  UI) — preserve those validation paths when editing `settingsLoad()`,
  `sourcesLoad()`, or `storeInit()`.
