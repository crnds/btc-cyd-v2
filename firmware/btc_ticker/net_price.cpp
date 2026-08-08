#include "net_price.h"
#include "net_http.h"
#include "sources.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// File-scope (not function-local) so fetchPriceRelease() can tear the
// session down from outside fetchPrice() — see its declaration in the
// header for why that's needed.
static WiFiClientSecure tls;
static HTTPClient http;
static bool fresh = true;  // true -> (re)configure + full handshake next GET

// Body-size guard for arbitrary user-pasted APIs (Binance/Kraken responses
// are well under 1KB) — generous against the heap typically free while
// fetchPrice() runs (see AGENTS.md's heap-discipline notes), just enough to
// keep a pathological response from ballooning heap. http.getString()
// already buffers the whole body before this check runs, so this bounds
// what deserializeJson() is asked to parse, not the wire read itself; an
// oversized body simply fails the fetch rather than being accepted
// truncated-but-parseable.
static const size_t PRICE_BODY_CAP = 16384;

// Price polls at 1 Hz — a fresh TLS handshake per poll costs ~1-2s of mbedTLS
// CPU. This module keeps ONE keep-alive HTTP/1.1 session to the active price
// source (sources.h) so a steady-state poll is a single request on the
// already-open socket. Switching sources calls fetchPriceRelease() first
// (btc_ticker.ino's applySettingChange(), ROW_SOURCE case) so the next call
// re-begins clean against the new host.
bool fetchPrice(float& price, float& changePct, float& high24h, float& low24h) {
  const SourceCfg* src = sourcesActive();

  if (fresh) {
    configureHttpClient(http, tls);
    http.setReuse(true);         // default, kept explicit: HTTP/1.1 keep-alive
    fresh = false;
    // NOTE: never call useHTTP10() here — it forces _reuse=false in
    // HTTPClient, and an HTTP/1.0 response can't keep the socket alive.
  }

  bool ok = http.begin(tls, src->url);
  int code = ok ? http.GET() : -1;
  if (code != HTTP_CODE_OK) {
    Serial.printf("price GET failed: code %d\n", code);
    // full teardown so the next attempt starts with a clean TCP+TLS
    // handshake — covers server-closed-idle-socket / half-open cases
    http.end();
    tls.stop();
    fresh = true;
    return false;
  }

  String body = http.getString();
  http.end();                    // keeps the socket open when reusable
  if (body.length() > PRICE_BODY_CAP) return false;

  // No fixed-key filter here (unlike the old Binance-only version) — field
  // names come from SourceCfg at runtime, not compile-time constants, so the
  // whole body has to land in the tree before jsonPath() can walk it.
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;

  JsonVariantConst p = jsonPath(doc, src->pPrice);
  if (p.isNull()) return false;
  price = p.as<float>();  // ArduinoJson coerces numeric-looking strings too

  JsonVariantConst c = jsonPath(doc, src->pChange);
  if (!c.isNull()) {
    changePct = c.as<float>();
  } else {
    // Kraken (and sources like it) have no ready-made change% field — derive
    // it from today's open instead, if the source configured one.
    JsonVariantConst o = jsonPath(doc, src->pOpen);
    float open = o.isNull() ? 0 : o.as<float>();
    changePct = (open != 0) ? (price / open - 1.0f) * 100.0f : NAN;
  }

  JsonVariantConst h = jsonPath(doc, src->pHigh);
  high24h = h.isNull() ? NAN : h.as<float>();
  JsonVariantConst l = jsonPath(doc, src->pLow);
  low24h = l.isNull() ? NAN : l.as<float>();

  return price > 0;
}

// Tears down the persistent session so its ~45KB of mbedTLS session heap is
// released before a heavier one-shot fetch (klines backfill, config-mode web
// server) needs headroom for its own handshake. The next fetchPrice() call
// transparently re-connects.
void fetchPriceRelease() {
  if (fresh) return;
  http.end();
  tls.stop();
  fresh = true;
}
