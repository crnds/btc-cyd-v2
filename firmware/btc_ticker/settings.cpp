#include "settings.h"
#include "candles.h"
#include "sources.h"

Settings gSettings = {5, 0, 0, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 1};

// 1% is first in order (1%, 5%, 25%, 50%, 75%, 100%, Auto).
// getAutoBrightnessVal() maps to indices 1-5 as its 5 LDR levels,
// and index 6 is hardcoded elsewhere as the "Auto" special case.
const uint8_t BRI_VAL[BRI_COUNT] = {3, 13, 64, 128, 191, 255, 0};
const char* const BRI_LABEL[BRI_COUNT] = {"1%", "5%", "25%", "50%", "75%", "100%", "Auto"};

const uint32_t PRICE_IV_MS[PRICE_IV_COUNT] = {1000, 5000, 10000, 60000, 300000};
const char* const PRICE_IV_LABEL[PRICE_IV_COUNT] = {"1s", "5s", "10s", "1m", "5m"};

const uint32_t CANDLE_IV_SEC[CANDLE_IV_COUNT] = {300, 900, 1800, 3600, 14400, 86400};
const char* const CANDLE_IV_LABEL[CANDLE_IV_COUNT] = {"5m", "15m", "30m", "1h", "4h", "1d"};

const uint32_t RANGE_SEC[RANGE_COUNT] = {12UL * 3600, 24UL * 3600, 7UL * 24 * 3600, 30UL * 24 * 3600};
const char* const RANGE_LABEL[RANGE_COUNT] = {"12h", "24h", "7D", "30D"};

const char* const STYLE_LABEL[STYLE_COUNT] = {"Red/Green", "Black/White", "Line"};

// Blue-light reduction levels (see uiSetNightShift in ui.cpp) — manual-only,
// no schedule, unlike the red-only night mode.
const char* const NSHIFT_LABEL[NSHIFT_COUNT] = {"Off", "Mild", "Strong"};

// Backlight duty used while red-only night mode is active (see
// applyNightBrightness in btc_ticker.ino) — same 0-255 PWM scale as
// BRI_VAL, so 1% matches BRI_VAL[0] exactly and the rest are that scale's
// linear percentages.
const uint8_t NIGHT_BRI_VAL[NIGHT_BRI_COUNT] = {3, 26, 51, 77};
const char* const NIGHT_BRI_LABEL[NIGHT_BRI_COUNT] = {"1%", "10%", "20%", "30%"};

static const char* const ONOFF_LABEL[2] = {"Off", "On"};

// Per-row metadata: which Settings field a row reads/writes, its option
// labels/count, and its NVS key/default. Collapses what used to be 4
// parallel switch(row) statements (one per accessor) plus a 5th in
// settingsSet and one hand-written line per field in settingsLoad/
// settingsSaveRow — adding a row now only means one new entry here, not a
// case in five different places (see AGENTS.md's Settings section).
// ROW_FORGET_AP is an action row, not a value: field/nvsKey are null and
// count is 0, so every accessor below falls through to its empty/no-op case.
struct RowMeta {
  uint8_t Settings::*field;
  const char* const* labels;
  uint8_t count;
  const char* nvsKey;
  uint8_t defaultVal;
};

static const RowMeta ROW_META[ROW_COUNT] = {
  {&Settings::briIdx,      BRI_LABEL,       BRI_COUNT,       "s.bri",  5},
  {&Settings::flip,        ONOFF_LABEL,     2,               "s.flip", 0},
  {&Settings::priceIvIdx,  PRICE_IV_LABEL,  PRICE_IV_COUNT,  "s.pIv",  0},
  {&Settings::candleIvIdx, CANDLE_IV_LABEL, CANDLE_IV_COUNT, "s.cIv",  0},
  {&Settings::rangeIdx,    RANGE_LABEL,     RANGE_COUNT,     "s.rng",  1},
  {&Settings::styleIdx,    STYLE_LABEL,     STYLE_COUNT,     "s.sty",  0},
  {&Settings::nightEn,     ONOFF_LABEL,     2,               "s.nit",  1},
  {&Settings::nightForce,  ONOFF_LABEL,     2,               "s.nf",   0},
  {&Settings::nightShift,  NSHIFT_LABEL,    NSHIFT_COUNT,    "s.nsh",  0},
  {&Settings::nightBriIdx, NIGHT_BRI_LABEL, NIGHT_BRI_COUNT, "s.nbri", 1},
  {&Settings::rangeBar,    ONOFF_LABEL,     2,               "s.rbar", 1},
  {&Settings::cdcZone,     ONOFF_LABEL,     2,               "s.cdcz", 0},
  {&Settings::showPrice,   ONOFF_LABEL,     2,               "s.spri", 1},
  {&Settings::largePrice,  ONOFF_LABEL,     2,               "s.lpri", 0},
  {&Settings::showDate,    ONOFF_LABEL,     2,               "s.sdat", 1},
  {&Settings::showClock,   ONOFF_LABEL,     2,               "s.sclk", 1},
  {nullptr,                nullptr,         0,               nullptr,  0},  // ROW_SOURCE: see accessors below
  {nullptr,                nullptr,         0,               nullptr,  0},  // ROW_FORGET_AP
  {&Settings::prevCandleIvIdx, CANDLE_IV_LABEL, CANDLE_IV_COUNT, "s.pciv", 0},  // hidden, never in SET_ITEMS
  {&Settings::prevRangeIdx,    RANGE_LABEL,     RANGE_COUNT,     "s.prng", 1},  // hidden, never in SET_ITEMS
  {&Settings::showSysmon,      ONOFF_LABEL,     2,               "s.smon", 1},
};

// ROW_SOURCE's value/options come from sources.cpp's registry (gSrc/
// gSrcCount/gSrcActive), not a Settings field — its ROW_META entry is null
// like ROW_FORGET_AP's, but unlike that pure action row it DOES have a value
// and options, just not ones ROW_META can point a member pointer at (the
// list is variable-length/variable-content). Special-cased here instead.
const char* settingsValueLabel(int row) {
  if (row == ROW_SOURCE) return gSrc[gSrcActive].title;
  const RowMeta& m = ROW_META[row];
  return m.field ? m.labels[gSettings.*m.field] : "";
}

int settingsOptionCount(int row) {
  if (row == ROW_SOURCE) return gSrcCount;
  return ROW_META[row].count;
}

const char* settingsOptionLabel(int row, int idx) {
  if (row == ROW_SOURCE) return gSrc[idx].title;
  const RowMeta& m = ROW_META[row];
  return m.labels ? m.labels[idx] : "";
}

uint8_t settingsOptionIndex(int row) {
  if (row == ROW_SOURCE) return (uint8_t)gSrcActive;
  const RowMeta& m = ROW_META[row];
  return m.field ? gSettings.*m.field : 0;
}

void settingsLoad(Preferences& p) {
  // One-time migration: "30m" was inserted at index 2 of CANDLE_IV_SEC/
  // CANDLE_IV_LABEL (old layout was {5m,15m,1h,4h}; new is {5m,15m,30m,1h,
  // 4h}), which silently reinterprets any already-persisted s.cIv >= 2 as
  // the wrong interval. Bump such a value up by one so it still names the
  // same time interval, then mark migrated so this only ever runs once. A
  // fresh device (no "s.cIv" key yet) has nothing to migrate.
  if (!p.isKey("s.civM")) {
    if (p.isKey("s.cIv")) {
      uint8_t raw = p.getUChar("s.cIv", 0);
      if (raw >= 2) p.putUChar("s.cIv", (uint8_t)(raw + 1));
    }
    p.putUChar("s.civM", 1);
  }

  for (int r = 0; r < ROW_COUNT; r++) {
    const RowMeta& m = ROW_META[r];
    if (!m.field) continue;  // action row (ROW_FORGET_AP): nothing to load
    uint8_t v = p.getUChar(m.nvsKey, m.defaultVal);
    if (v >= m.count) v = m.defaultVal;
    gSettings.*m.field = v;
  }

  // A combo persisted before this auto-adjust logic existed (or corrupted
  // NVS) could be invalid on load; fix it up the same way settingsSet does.
  if ((uint32_t)RANGE_SEC[gSettings.rangeIdx] / CANDLE_IV_SEC[gSettings.candleIvIdx] > (uint32_t)MAX_CANDLES) {
    gSettings.rangeIdx = 1;
  }
}

void settingsSaveRow(Preferences& p, int row) {
  const RowMeta& m = ROW_META[row];
  if (!m.field) return;  // action row: nothing to persist
  p.putUChar(m.nvsKey, gSettings.*m.field);
}

uint32_t settingsSet(int row, uint8_t idx) {
  if (row < 0 || row >= ROW_COUNT) return 0;
  if (idx >= (uint8_t)settingsOptionCount(row)) return 0;
  if (idx == settingsOptionIndex(row)) return 0;

  if (row == ROW_SOURCE) {
    // Must be guarded before the generic body below, which unconditionally
    // dereferences ROW_META[row].field — null for this row (see ROW_META).
    // RAM-only, like the generic path: btc_ticker.ino's applyMask() persists
    // the blob via sourcesSave() when it sees the ROW_SOURCE bit, since
    // settingsSaveRow() is a no-op here (nothing for it to write).
    return sourcesSetActive((int)idx) ? (uint32_t)(1u << ROW_SOURCE) : 0;
  }

  if (row == ROW_CDC_ZONE) {
    // Forces Candle size / Time range to 1d / 30D while on (ui.cpp/
    // btc_ticker.ino use settingsRowLocked() to lock those rows in the UI
    // while this is set) and restores whatever they were when turning back
    // off. Including ROW_CANDLE_IV/ROW_RANGE in the returned mask reuses
    // applyMask()/applySettingChange()'s existing persist + candle-reset/
    // backfill side effects for those rows unchanged.
    gSettings.cdcZone = idx;
    if (idx) {
      gSettings.prevCandleIvIdx = gSettings.candleIvIdx;
      gSettings.prevRangeIdx    = gSettings.rangeIdx;
      gSettings.candleIvIdx = 5;  // "1d"  — CANDLE_IV_LABEL's last entry
      gSettings.rangeIdx    = 3;  // "30D" — RANGE_LABEL's last entry
    } else {
      gSettings.candleIvIdx = gSettings.prevCandleIvIdx;
      gSettings.rangeIdx    = gSettings.prevRangeIdx;
    }
    return (uint32_t)(1u << ROW_CDC_ZONE) | (uint32_t)(1u << ROW_CANDLE_IV) |
           (uint32_t)(1u << ROW_RANGE) | (uint32_t)(1u << ROW_PREV_CANDLE_IV) |
           (uint32_t)(1u << ROW_PREV_RANGE);
  }

  uint32_t mask = (uint32_t)(1u << row);
  gSettings.*ROW_META[row].field = idx;

  uint32_t count = RANGE_SEC[gSettings.rangeIdx] / CANDLE_IV_SEC[gSettings.candleIvIdx];
  if (count > (uint32_t)MAX_CANDLES) {
    if (row == ROW_CANDLE_IV) {
      // Shrink to the widest range that still fits this candle size.
      for (int r = RANGE_COUNT - 1; r >= 0; r--) {
        if (RANGE_SEC[r] / CANDLE_IV_SEC[gSettings.candleIvIdx] <= (uint32_t)MAX_CANDLES) {
          gSettings.rangeIdx = (uint8_t)r;
          break;
        }
      }
      mask |= (uint32_t)(1u << ROW_RANGE);
    } else {
      // Grow to the smallest candle bucket that still fits this range.
      for (int c = 0; c < CANDLE_IV_COUNT; c++) {
        if (RANGE_SEC[gSettings.rangeIdx] / CANDLE_IV_SEC[c] <= (uint32_t)MAX_CANDLES) {
          gSettings.candleIvIdx = (uint8_t)c;
          break;
        }
      }
      mask |= (uint32_t)(1u << ROW_CANDLE_IV);
    }
  }
  return mask;
}

bool settingsRowLocked(int row) {
  return gSettings.cdcZone && (row == ROW_CANDLE_IV || row == ROW_RANGE);
}
