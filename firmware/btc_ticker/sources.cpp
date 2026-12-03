#include <Arduino.h>
#include "sources.h"
#include <ctype.h>
#include <string.h>

SourceCfg gSrc[SRC_MAX];
int gSrcCount = 0;
int gSrcActive = 0;

static const char* NVS_KEY = "s.srcs";
static const uint32_t SRC_BLOB_MAGIC = 0x31435253;  // 'SRC1' little-endian, see store.cpp's STORE_MAGIC

struct __attribute__((packed)) SrcBlobHeader {
  uint32_t magic;
  uint8_t count;
  uint8_t activeIdx;
};

// Seven keyless BTC/USDT(-equivalent) exchange APIs — see sources.h's header
// comment for why paths are dotted strings, not per-exchange code. Every
// field/response shape below was confirmed against a live request, not
// guessed from docs (exchanges reuse field *names* across very different
// *semantics* — see the pChange notes).
//
//  - Binance: flat object, price/high/low/change% all ready-made strings.
//  - Kraken: nested under the pair name; names it "XBTUSDT". c.0 = last
//    trade price, h.1/l.1 = 24h high/low (index 1 of its [today,
//    last24h] pair), o = today's open. No ready-made change%, so pOpen is
//    set instead and net_price.cpp derives it.
//  - Bybit: result.list is a 1-element array (spot ticker). Its
//    price24hPcnt is a FRACTION (e.g. "0.0038" = 0.38%), not a percent —
//    incompatible with pChange's percent contract, so pOpen
//    (prevPrice24h) is used instead, same derivation as Kraken.
//  - Bitget: data is a 1-element array. Its change24h is also a fraction
//    (same issue as Bybit) — pOpen ("open") used instead.
//  - Gate.io: response is a JSON array at the top level (no wrapper
//    object), hence the leading "0." in every path — jsonPath()/JS
//    jsonPath() both support indexing the root variant directly. Its
//    change_percentage is already a proper percent (verified against a
//    manual (last-open)/open recompute), so pChange is used directly here.
//  - Bitstamp: flat object, BTC/USD (not USDT — a fiat pair, not a
//    stablecoin one, though the two track within a few bps). percent_change_24
//    is a ready-made percent (verified against (last/open_24-1)*100), same
//    shape class as Binance/Gate.io.
//  - Bitkub: Thai exchange, BTC/USDT. Like Gate.io the response is a bare
//    top-level array (1 element for ?sym=BTC_USDT), hence the "0." paths.
//    Prices are strings; percent_change is already a proper percent
//    (checked against last vs the day's open), so pChange is used directly.
static const SourceCfg DEFAULT_SOURCES[7] = {
  {"Binance", "https://api.binance.com/api/v3/ticker/24hr?symbol=BTCUSDT",
   "lastPrice", "priceChangePercent", "highPrice", "lowPrice", ""},
  {"Kraken", "https://api.kraken.com/0/public/Ticker?pair=XBTUSDT",
   "result.XBTUSDT.c.0", "", "result.XBTUSDT.h.1", "result.XBTUSDT.l.1", "result.XBTUSDT.o"},
  {"Bybit", "https://api.bybit.com/v5/market/tickers?category=spot&symbol=BTCUSDT",
   "result.list.0.lastPrice", "", "result.list.0.highPrice24h", "result.list.0.lowPrice24h",
   "result.list.0.prevPrice24h"},
  {"Bitget", "https://api.bitget.com/api/v2/spot/market/tickers?symbol=BTCUSDT",
   "data.0.lastPr", "", "data.0.high24h", "data.0.low24h", "data.0.open"},
  {"Gate.io", "https://api.gateio.ws/api/v4/spot/tickers?currency_pair=BTC_USDT",
   "0.last", "0.change_percentage", "0.high_24h", "0.low_24h", ""},
  {"Bitstamp", "https://www.bitstamp.net/api/v2/ticker/btcusd/",
   "last", "percent_change_24", "high", "low", ""},
  {"Bitkub", "https://api.bitkub.com/api/v3/market/ticker?sym=BTC_USDT",
   "0.last", "0.percent_change", "0.high_24_hr", "0.low_24_hr", ""},
};

static void seedDefaults() {
  memcpy(gSrc, DEFAULT_SOURCES, sizeof(DEFAULT_SOURCES));
  gSrcCount = sizeof(DEFAULT_SOURCES) / sizeof(DEFAULT_SOURCES[0]);
  gSrcActive = 0;
}

// A firmware upgrade that adds a new built-in source (e.g. Bitstamp
// added after five shipped) would otherwise never reach a
// device that already has a *valid* blob saved — the loader below only
// falls back to DEFAULT_SOURCES on an empty/corrupt blob, never merges into
// a good one. This appends any default not already present, matched by
// `url` (not `title`): the URL is the source's real identity — polling the
// same endpoint twice under two titles is the failure mode worth avoiding,
// whereas a user renaming a default's title is cosmetic and shouldn't cause
// a duplicate. Never reorders or replaces existing entries, so a user's own
// edits and gSrcActive are untouched. Returns true if anything was added.
const SourceCfg* sourcesDefaultByUrl(const char* url) {
  for (const SourceCfg& d : DEFAULT_SOURCES) {
    if (strcmp(d.url, url) == 0) return &d;
  }
  return nullptr;
}

int sourcesDefaultCount() { return sizeof(DEFAULT_SOURCES) / sizeof(DEFAULT_SOURCES[0]); }

const SourceCfg* sourcesDefaultAt(int i) {
  return (i >= 0 && i < sourcesDefaultCount()) ? &DEFAULT_SOURCES[i] : nullptr;
}

static bool mergeMissingDefaults() {
  bool changed = false;
  int nDefaults = sizeof(DEFAULT_SOURCES) / sizeof(DEFAULT_SOURCES[0]);
  for (int d = 0; d < nDefaults && gSrcCount < SRC_MAX; d++) {
    bool present = false;
    for (int i = 0; i < gSrcCount; i++) {
      if (strcmp(gSrc[i].url, DEFAULT_SOURCES[d].url) == 0) {
        present = true;
        // Built-in titles are locked (net_config.cpp refuses to save a
        // changed one) — heal a list saved before the lock existed.
        if (strcmp(gSrc[i].title, DEFAULT_SOURCES[d].title) != 0) {
          strncpy(gSrc[i].title, DEFAULT_SOURCES[d].title, SRC_TITLE_LEN - 1);
          gSrc[i].title[SRC_TITLE_LEN - 1] = '\0';
          changed = true;
        }
        break;
      }
    }
    if (!present) {
      gSrc[gSrcCount++] = DEFAULT_SOURCES[d];
      changed = true;
      Serial.printf("sources: merged missing default \"%s\"\n", DEFAULT_SOURCES[d].title);
    }
  }
  return changed;
}

// A field must contain a NUL within its own buffer — otherwise a torn/
// corrupted write could run string functions off the end of the struct.
static bool hasNul(const char* s, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '\0') return true;
  }
  return false;
}

bool sourcesValidateOne(const SourceCfg& s) {
  if (!hasNul(s.title, SRC_TITLE_LEN) || s.title[0] == '\0') return false;
  if (!hasNul(s.url, SRC_URL_LEN)) return false;
  if (strncmp(s.url, "https://", 8) != 0) return false;  // keyless HTTPS only
  if (!hasNul(s.pPrice, SRC_PATH_LEN) || s.pPrice[0] == '\0') return false;
  if (!hasNul(s.pChange, SRC_PATH_LEN)) return false;
  if (!hasNul(s.pHigh, SRC_PATH_LEN)) return false;
  if (!hasNul(s.pLow, SRC_PATH_LEN)) return false;
  if (!hasNul(s.pOpen, SRC_PATH_LEN)) return false;
  return true;
}

void sourcesLoad(Preferences& p) {
  size_t len = p.getBytesLength(NVS_KEY);
  if (len < sizeof(SrcBlobHeader)) {
    seedDefaults();
    Serial.println("sources: defaults (no blob)");
    return;
  }

  uint8_t* buf = (uint8_t*)malloc(len);
  if (!buf) {
    seedDefaults();
    Serial.println("sources: malloc failed, defaults");
    return;
  }
  p.getBytes(NVS_KEY, buf, len);

  SrcBlobHeader hdr;
  memcpy(&hdr, buf, sizeof(hdr));
  size_t expected = sizeof(SrcBlobHeader) + (size_t)hdr.count * sizeof(SourceCfg);
  if (hdr.magic != SRC_BLOB_MAGIC || hdr.count == 0 || hdr.count > SRC_MAX || len != expected) {
    free(buf);
    seedDefaults();
    Serial.println("sources: blob invalid (magic/size), defaults reseeded");
    return;
  }

  const SourceCfg* recs = (const SourceCfg*)(buf + sizeof(SrcBlobHeader));
  // Heap-transient, not stack — at SRC_MAX=24 this is up to ~10KB, well
  // over the loop task's entire 8KB stack (same discipline as the backfill
  // staging buffer in btc_ticker.ino; see AGENTS.md's heap-discipline notes).
  SourceCfg* staged = (SourceCfg*)malloc(sizeof(SourceCfg) * hdr.count);
  if (!staged) {
    free(buf);
    seedDefaults();
    Serial.println("sources: staging malloc failed, defaults");
    return;
  }
  int valid = 0;
  for (int i = 0; i < hdr.count; i++) {
    if (sourcesValidateOne(recs[i])) staged[valid++] = recs[i];
  }
  free(buf);

  if (valid == 0) {
    free(staged);
    seedDefaults();
    Serial.println("sources: all entries invalid, defaults reseeded");
    return;
  }
  memcpy(gSrc, staged, sizeof(SourceCfg) * valid);
  free(staged);
  gSrcCount = valid;
  gSrcActive = (hdr.activeIdx < valid) ? hdr.activeIdx : 0;
  Serial.printf("sources: loaded %d/%d valid, active=%d (%s)\n", valid, hdr.count, gSrcActive,
                gSrc[gSrcActive].title);

  if (mergeMissingDefaults()) sourcesSave(p);
}

void sourcesSave(Preferences& p) {
  SrcBlobHeader hdr = {SRC_BLOB_MAGIC, (uint8_t)gSrcCount, (uint8_t)gSrcActive};
  size_t total = sizeof(hdr) + sizeof(SourceCfg) * (size_t)gSrcCount;
  uint8_t* buf = (uint8_t*)malloc(total);
  if (!buf) {
    Serial.println("sources: save malloc failed, blob unchanged");
    return;
  }
  memcpy(buf, &hdr, sizeof(hdr));
  memcpy(buf + sizeof(hdr), gSrc, sizeof(SourceCfg) * (size_t)gSrcCount);
  // putBytes() returns the byte count written, 0 on failure (e.g. NVS
  // partition full) — worth checking now that a full SRC_MAX list is a
  // meaningfully large blob (~10KB), not the couple hundred bytes a 2-3
  // source list used to be. A failed save leaves the NVS copy stale (still
  // whatever was last written), but gSrc/gSrcActive in RAM already reflect
  // the new list either way, so the running device isn't affected — only a
  // reboot before the next successful save would revert to the old list.
  size_t written = p.putBytes(NVS_KEY, buf, total);
  if (written != total) {
    Serial.printf("sources: save wrote %u/%u bytes, NVS may be full\n",
                  (unsigned)written, (unsigned)total);
  }
  free(buf);
}

const SourceCfg* sourcesActive() {
  return &gSrc[gSrcActive];
}

bool sourcesSetActive(int i) {
  if (i < 0 || i >= gSrcCount) return false;
  gSrcActive = i;
  return true;
}

JsonVariantConst jsonPath(JsonVariantConst root, const char* path) {
  if (!path || !path[0]) return JsonVariantConst();
  char buf[SRC_PATH_LEN];
  strncpy(buf, path, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = '\0';

  JsonVariantConst cur = root;
  char* seg = strtok(buf, ".");
  while (seg && !cur.isNull()) {
    bool isIndex = true;
    for (const char* c = seg; *c; c++) {
      if (!isdigit((unsigned char)*c)) { isIndex = false; break; }
    }
    cur = isIndex ? cur[(size_t)atoi(seg)] : cur[seg];
    seg = strtok(nullptr, ".");
  }
  return cur;
}
