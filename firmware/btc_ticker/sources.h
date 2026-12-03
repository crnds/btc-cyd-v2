#pragma once
#include <stdint.h>
#include <Preferences.h>
#include <ArduinoJson.h>

// Live price is fetched from a user-selectable, user-extensible list of
// keyless HTTPS JSON APIs instead of a single hardcoded Binance URL. Each
// entry names where the four numbers the dashboard needs (last price, 24h
// change %, 24h high, 24h low) live in that API's JSON response as a dotted
// path (see jsonPath() below) — this is what lets one struct/one parser
// describe both Binance's flat payload (`lastPrice`) and Kraken's
// nested one (`result.XBTUSDT.c.0`) without per-exchange code. Candle
// backfill is a separate, deliberately Binance-only concern (net_klines.cpp
// bracket-scans Binance's specific `/api/v3/klines` array shape) — switching
// the price source never touches it.
// 24 sources * ~420 bytes/record + 6-byte header ≈ 10.1KB worst case — the
// "s.srcs" blob is a single nvs_set_blob() value, which (unlike
// nvs_set_str()'s separate, much smaller 4000-byte cap) supports up to
// ~97.6% of the "nvs" partition minus 4000 bytes; the huge_app partition
// scheme's "nvs" partition is 20KB (huge_app.csv), so the ceiling here is
// ~15.6KB — comfortably above the ~10.1KB worst case, leaving headroom for
// settings.cpp's own scalar keys and wear-leveling free space. The picker
// scrolls (ui.cpp's pickerRowH()) so this can grow further later without
// another UI change if it's ever not enough.
static const int SRC_MAX       = 24;  // generous headroom over the 7 seeded defaults
static const int SRC_TITLE_LEN = 20;
static const int SRC_URL_LEN   = 160;
static const int SRC_PATH_LEN  = 48;

struct SourceCfg {
  char title[SRC_TITLE_LEN];    // e.g. "Binance"
  char url[SRC_URL_LEN];        // full keyless HTTPS GET URL
  char pPrice[SRC_PATH_LEN];    // required, e.g. "lastPrice" / "result.XBTUSDT.c.0"
  char pChange[SRC_PATH_LEN];   // may be empty
  char pHigh[SRC_PATH_LEN];     // may be empty
  char pLow[SRC_PATH_LEN];      // may be empty
  char pOpen[SRC_PATH_LEN];     // may be empty; if pChange is empty but this
                                 // isn't, net_price.cpp derives change% from
                                 // (price/open - 1) * 100
};

extern SourceCfg gSrc[SRC_MAX];
extern int gSrcCount;   // 1..SRC_MAX, always >= 1 after sourcesLoad()
extern int gSrcActive;  // 0..gSrcCount-1

// Loads the source list from the "s.srcs" blob in the already-open `p`
// ("ticker" namespace, same one settingsLoad() uses). The list is
// variable-count/variable-content, so unlike settings.cpp's per-field
// scalar keys this is one blob: {magic, count, activeIdx, SourceCfg[count]}.
// Validation is whole-record, mirroring store.cpp's candle-record discipline
// rather than settingsLoad()'s per-field clamp-to-default (a partial fixup
// doesn't make sense for a variable-shape list): magic/count/size mismatch,
// or a record failing structural checks (NUL-terminated fields, non-empty
// title/pPrice, url starting "https://") is dropped; zero valid records
// (fresh device, or corrupted NVS) reseeds the built-in defaults below.
// Separately, once a valid blob is loaded, any built-in default whose url
// isn't already in the list is appended (see mergeMissingDefaults() in
// sources.cpp) — this is what makes a firmware upgrade that adds a new
// default (e.g. Bitstamp) show up on a device that already has
// a saved list, without disturbing the user's own entries or active
// selection; the merged list is saved back immediately.
// Call once from setup(), right after settingsLoad(prefs).
void sourcesLoad(Preferences& p);

// Persists the current gSrc[0..gSrcCount)/gSrcActive as one blob. Called
// after any change to the list (web config Save & Apply) or just the active
// index (settings picker) — see sourcesSetActive().
void sourcesSave(Preferences& p);

// Never null: count >= 1 is guaranteed by sourcesLoad()'s reseed-on-empty
// and by the web config save handler refusing to persist an empty list.
const SourceCfg* sourcesActive();

// Structural check shared by sourcesLoad() (drop-and-reseed on a corrupted
// blob) and net_config.cpp's /api/save handler (reject-with-reason on a bad
// user submission, before anything is persisted): every char[] field is
// NUL-terminated within its own buffer, title/pPrice are non-empty, and url
// starts with "https://" (keyless HTTPS GET only).
bool sourcesValidateOne(const SourceCfg& s);

// Built-in (locked) sources: the defaults can be reordered, made active and
// have their JSON paths edited, but never removed, renamed or re-pointed.
// A source is built-in iff its url matches a default's url. Lookup returns
// null for user-added sources. net_config.cpp enforces the lock on save.
const SourceCfg* sourcesDefaultByUrl(const char* url);
int sourcesDefaultCount();
const SourceCfg* sourcesDefaultAt(int i);

// RAM-only: bounds-checks and sets gSrcActive. Does not touch NVS — mirrors
// settingsSet()'s shape (mutate now, caller persists). settings.cpp's
// settingsSet(ROW_SOURCE, idx) calls this; btc_ticker.ino's applyMask()
// calls sourcesSave() explicitly when the ROW_SOURCE bit is set, since this
// row's ROW_META entry has a null field and settingsSaveRow() is a no-op
// for it (the blob is its own store, not a Settings field).
bool sourcesSetActive(int i);

// Walks a dotted path ("lastPrice", "result.XBTUSDT.c.0") through a parsed
// JSON tree: a segment that's all digits is an array index, anything else is
// an object key. This is what lets one struct (SourceCfg above) describe
// both Binance's flat payload and Kraken's nested one without per-exchange
// parsing code. Shared by net_price.cpp's live poll and net_config.cpp's
// /api/test one-shot fetch, so both interpret a source's paths identically.
// Returns a null variant if any segment is missing/empty/out of range —
// callers treat that as "field absent" (NAN, or a failed test).
JsonVariantConst jsonPath(JsonVariantConst root, const char* path);
