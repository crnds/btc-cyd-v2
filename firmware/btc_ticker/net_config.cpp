#include "net_config.h"
#include "net_http.h"
#include "net_price.h"
#include "sources.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFiClientSecure.h>
#include <string.h>

// Same port as wifi_portal.cpp's WebServer — never a real collision since
// Page::WIFI_SETUP (SoftAP) and Page::PRICE_CFG (STA) can't both be the
// current page in this single-threaded loop, so at most one of the two
// WebServer instances is ever begin()'d at a time.
static WebServer server(80);

// Body-size guard, same rationale as net_price.cpp's PRICE_BODY_CAP: a
// worst-case /api/save submission (SRC_MAX=24 sources, every field at its
// max length, plus JSON field-name/quote/comma overhead) comes to roughly
// 11.6KB — this leaves comfortable headroom above that (and above the
// packed NVS blob's own ~10.1KB worst case, sources.h) while still catching
// a malformed/huge POST before it balloons heap.
static const size_t BODY_CAP = 24576;

// One-shot test fetch needs its own mbedTLS handshake (~45KB) on top of
// whatever this WebServer request itself is holding — refuse rather than
// risk an alloc failure mid－fetch. Config mode has already released the
// price poll's persistent session (~168KB typically free per AGENTS.md's
// heap-discipline notes), so tripping this floor would mean something else
// unexpected is eating heap.
static const uint32_t TEST_MIN_FREE_HEAP = 60000;

static void copyField(char* dst, size_t dstLen, JsonVariantConst v) {
  const char* s = v.is<const char*>() ? v.as<const char*>() : nullptr;
  if (!s) {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, s, dstLen - 1);
  dst[dstLen - 1] = '\0';
}

// Builds a SourceCfg from one element of the JSON the web page posts —
// shared by /api/save (one call per list entry) and /api/test (a single
// standalone source). Missing/wrong-typed fields become empty strings,
// which sourcesValidateOne() (for /api/save) or a null jsonPath() result
// (for /api/test) then reject on their own terms — this function itself
// never fails.
static void parseSourceJson(JsonVariantConst obj, SourceCfg& out) {
  copyField(out.title, SRC_TITLE_LEN, obj["title"]);
  copyField(out.url, SRC_URL_LEN, obj["url"]);
  copyField(out.pPrice, SRC_PATH_LEN, obj["pPrice"]);
  copyField(out.pChange, SRC_PATH_LEN, obj["pChange"]);
  copyField(out.pHigh, SRC_PATH_LEN, obj["pHigh"]);
  copyField(out.pLow, SRC_PATH_LEN, obj["pLow"]);
  copyField(out.pOpen, SRC_PATH_LEN, obj["pOpen"]);
}

// ── HTML (vanilla JS, no frameworks; same dark tokens as wifi_portal.cpp's
// PORTAL_HTML: #08090d bg, #F4620E amber accent) ──────────────────────────
static const char CONFIG_HTML[] = R"HTML(<!DOCTYPE html><html><head>
<meta name=viewport content='width=device-width,initial-scale=1'>
<title>Price Sources</title><style>
body{font-family:sans-serif;background:#08090d;color:#f1f5f9;padding:16px;max-width:720px;margin:0 auto}
h1{font-size:20px;margin-bottom:2px}p.sub{color:#9ca2ad;margin-top:0;font-size:13px}
.row{background:#101418;border:1px solid #292d31;border-radius:8px;padding:10px;margin:10px 0}
.row .top{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.row input[type=text]{background:#161b27;border:1px solid #333;color:#fff;border-radius:6px;
  padding:8px;font-size:14px}
.row .title{width:120px}.row .url{flex:1;min-width:200px}
button{background:#212529;border:1px solid #333;color:#fff;border-radius:6px;padding:8px 10px;
  font-size:13px;cursor:pointer}
button.primary{background:#F4620E;border:0;color:#08090d;font-weight:bold}
button.danger{color:#ff5163}
.adv{display:none;margin-top:10px;padding-top:10px;border-top:1px solid #292d31}
.adv.open{display:block}
.adv label{display:block;font-size:11px;color:#73828c;margin-top:6px}
.adv input{width:100%;box-sizing:border-box}
.testResult{font-size:12px;margin-left:8px}
footer{position:sticky;bottom:0;background:#08090d;border-top:1px solid #292d31;padding:12px 0;
  display:flex;align-items:center;gap:12px}
#msg{font-size:13px;color:#9ca2ad;flex:1}
#msg.err{color:#ff5163}#msg.ok{color:#3bdb7b}
</style></head><body>
<h1>Price Sources</h1><p class=sub>Pick, reorder, or add keyless APIs.</p>
<div id=rows></div>
<button onclick="addSource()">+ Add source</button>
<footer><span id=msg></span><button class=primary onclick="save()">Save &amp; Apply</button></footer>
<script>
let srcs = [], active = 0;

function field(cls, ph, val) {
  return `<input type=text class="${cls}" placeholder="${ph}" value="${val.replace(/"/g,'&quot;')}">`;
}

function render() {
  const rows = srcs.map((s, i) => `
    <div class=row data-i="${i}">
      <div class=top>
        <input type=radio name=active ${i===active?'checked':''} onchange="active=${i}">
        ${field('title','Title', s.title)}
        ${field('url','https://...', s.url)}
        <button ${i===0?'disabled':''} onclick="move(${i},-1)">&uarr;</button>
        <button ${i===srcs.length-1?'disabled':''} onclick="move(${i},1)">&darr;</button>
        <button onclick="toggleAdv(${i})">Advanced</button>
        <button onclick="test(${i})">Test</button>
        <button class=danger ${srcs.length<=1?'disabled':''} onclick="remove(${i})">&times; Remove</button>
        <span class=testResult id="test${i}"></span>
      </div>
      <div class="adv" id="adv${i}">
        <label>Price path (e.g. lastPrice, or result.XBTUSDT.c.0)</label>
        ${field('pPrice','required', s.pPrice)}
        <label>Change % path (optional)</label>
        ${field('pChange','optional', s.pChange)}
        <label>24h high path (optional)</label>
        ${field('pHigh','optional', s.pHigh)}
        <label>24h low path (optional)</label>
        ${field('pLow','optional', s.pLow)}
        <label>Open price path (optional; used to derive change% if Change % path is empty)</label>
        ${field('pOpen','optional', s.pOpen)}
      </div>
    </div>`).join('');
  document.getElementById('rows').innerHTML = rows;
  // Re-bind plain <input> edits back into the model (delegation avoids one
  // oninput handler per field).
  document.querySelectorAll('.row').forEach(row => {
    const i = +row.dataset.i;
    row.querySelectorAll('input[type=text]').forEach(inp => {
      const cls = inp.className;
      inp.oninput = () => { srcs[i][cls] = inp.value; };
    });
  });
}

function toggleAdv(i) { document.getElementById('adv'+i).classList.toggle('open'); }

function move(i, d) {
  const j = i + d;
  if (j < 0 || j >= srcs.length) return;
  [srcs[i], srcs[j]] = [srcs[j], srcs[i]];
  if (active === i) active = j; else if (active === j) active = i;
  render();
}

function remove(i) {
  if (srcs.length <= 1) return;
  srcs.splice(i, 1);
  if (active >= srcs.length) active = srcs.length - 1;
  else if (active > i) active--;
  render();
}

function addSource() {
  srcs.push({title:'New source', url:'https://', pPrice:'', pChange:'', pHigh:'', pLow:'', pOpen:''});
  render();
}

function setMsg(text, cls) {
  const m = document.getElementById('msg');
  m.textContent = text;
  m.className = cls || '';
}

async function test(i) {
  const el = document.getElementById('test'+i);
  el.textContent = 'testing...';
  try {
    const res = await fetch('/api/test', {method:'POST', body: JSON.stringify(srcs[i])});
    const text = await res.text();
    if (!res.ok) { el.textContent = '✗ ' + text; return; }
    const data = JSON.parse(text);
    el.textContent = '✓ ' + data.price;
  } catch (e) {
    el.textContent = '✗ ' + e.message;
  }
}

function validate() {
  if (srcs.length < 1) return 'Need at least one source.';
  for (const s of srcs) {
    if (!s.title.trim()) return 'Every source needs a title.';
    if (!s.url.startsWith('https://')) return 'URLs must start with https://.';
    if (!s.pPrice.trim()) return 'Every source needs a price path.';
  }
  return null;
}

async function save() {
  const err = validate();
  if (err) { setMsg(err, 'err'); return; }
  setMsg('Saving...');
  try {
    const res = await fetch('/api/save', {method:'POST', body: JSON.stringify({active, sources: srcs})});
    const text = await res.text();
    setMsg(res.ok ? 'Saved. The board is now polling the new list.' : text, res.ok ? 'ok' : 'err');
  } catch (e) {
    setMsg(e.message, 'err');
  }
}

fetch('/api/sources').then(r => r.json()).then(data => {
  srcs = data.sources;
  active = data.active;
  render();
});
</script></body></html>)HTML";

static void handleRoot() {
  server.send(200, "text/html", CONFIG_HTML);
}

static void handleApiSources() {
  JsonDocument doc;
  doc["active"] = gSrcActive;
  JsonArray arr = doc["sources"].to<JsonArray>();
  for (int i = 0; i < gSrcCount; i++) {
    JsonObject o = arr.add<JsonObject>();
    o["title"] = gSrc[i].title;
    o["url"] = gSrc[i].url;
    o["pPrice"] = gSrc[i].pPrice;
    o["pChange"] = gSrc[i].pChange;
    o["pHigh"] = gSrc[i].pHigh;
    o["pLow"] = gSrc[i].pLow;
    o["pOpen"] = gSrc[i].pOpen;
  }
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

// Parses+validates the whole posted list before touching gSrc/NVS — a bad
// submission (empty title, http:// url, ...) is rejected with a plain-text
// reason and the on-device list is left exactly as it was, same
// never-persist-a-bad-value discipline as sourcesLoad()'s boot-time check.
static void handleApiSave() {
  String body = server.arg("plain");
  if (body.length() > BODY_CAP) {
    server.send(400, "text/plain", "request too large");
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, body)) {
    server.send(400, "text/plain", "invalid JSON");
    return;
  }

  JsonArrayConst arr = doc["sources"].as<JsonArrayConst>();
  int count = arr.size();
  if (count < 1 || count > SRC_MAX) {
    char msg[24];
    snprintf(msg, sizeof(msg), "need 1-%d sources", SRC_MAX);
    server.send(400, "text/plain", msg);
    return;
  }

  // Staging buffer, not straight into gSrc — never partially overwrite the
  // live list with a submission that turns out invalid partway through.
  // Heap-transient, not stack — at SRC_MAX=24 this would be up to ~10KB,
  // well over the loop task's entire 8KB stack (same discipline as
  // sourcesLoad()'s staging buffer; see AGENTS.md's heap-discipline notes).
  SourceCfg* staged = (SourceCfg*)malloc(sizeof(SourceCfg) * (size_t)count);
  if (!staged) {
    server.send(503, "text/plain", "low memory, try again");
    return;
  }
  int i = 0;
  for (JsonVariantConst v : arr) {
    parseSourceJson(v, staged[i]);
    if (!sourcesValidateOne(staged[i])) {
      char msg[48];
      snprintf(msg, sizeof(msg), "source %d: title/url/price path invalid", i + 1);
      server.send(400, "text/plain", msg);
      free(staged);
      return;
    }
    i++;
  }

  int activeIdx = doc["active"] | 0;
  if (activeIdx < 0 || activeIdx >= count) activeIdx = 0;

  memcpy(gSrc, staged, sizeof(SourceCfg) * (size_t)count);
  free(staged);
  gSrcCount = count;
  gSrcActive = activeIdx;

  // Own local handle into the same "ticker" namespace settings.cpp/setup()
  // use — same self-contained open/write/close idiom as wifi_creds.cpp,
  // safe alongside the .ino's long-lived `prefs` handle (NVS supports
  // multiple open handles on one namespace; nothing here runs concurrently
  // with it, this is still the single-threaded loop task).
  Preferences p;
  p.begin("ticker", false);
  sourcesSave(p);
  p.end();

  // New active source (possibly a new host) takes effect on the very next
  // price job pass, no reboot.
  fetchPriceRelease();
  server.send(200, "text/plain", "saved");
}

// One-shot test fetch of a single (not-yet-saved) source — never touches
// gSrc/NVS, just proves the URL+paths actually resolve to a number before
// the user commits to Save & Apply.
static void handleApiTest() {
  if (ESP.getFreeHeap() < TEST_MIN_FREE_HEAP) {
    server.send(503, "text/plain", "low heap, try again");
    return;
  }

  String body = server.arg("plain");
  if (body.length() > BODY_CAP) {
    server.send(400, "text/plain", "request too large");
    return;
  }
  JsonDocument reqDoc;
  if (deserializeJson(reqDoc, body)) {
    server.send(400, "text/plain", "invalid JSON");
    return;
  }
  SourceCfg src;
  parseSourceJson(reqDoc, src);
  if (strncmp(src.url, "https://", 8) != 0 || src.pPrice[0] == '\0') {
    server.send(400, "text/plain", "url/price path required");
    return;
  }

  WiFiClientSecure tls;
  HTTPClient http;
  if (!httpGet(http, tls, src.url)) {
    server.send(502, "text/plain", "fetch failed");
    return;
  }
  String respBody = http.getString();
  http.end();
  if (respBody.length() > BODY_CAP) {
    server.send(502, "text/plain", "response too large");
    return;
  }

  JsonDocument respDoc;
  if (deserializeJson(respDoc, respBody)) {
    server.send(502, "text/plain", "invalid JSON response");
    return;
  }
  JsonVariantConst p = jsonPath(respDoc, src.pPrice);
  if (p.isNull()) {
    server.send(502, "text/plain", "price path not found in response");
    return;
  }

  JsonDocument out;
  out["price"] = p.as<float>();
  String outStr;
  serializeJson(out, outStr);
  server.send(200, "application/json", outStr);
}

// STA mode, not a captive portal — an unmatched path is just a 404, no
// redirect (contrast wifi_portal.cpp's handleNotFound()).
static void handleNotFound() {
  server.send(404, "text/plain", "not found");
}

void priceCfgStart() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/sources", HTTP_GET, handleApiSources);
  server.on("/api/save", HTTP_POST, handleApiSave);
  server.on("/api/test", HTTP_POST, handleApiTest);
  server.onNotFound(handleNotFound);
  server.begin();
}

void priceCfgLoop() {
  server.handleClient();
}

void priceCfgStop() {
  server.stop();
}
