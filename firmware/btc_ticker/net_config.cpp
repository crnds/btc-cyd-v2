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

// ── HTML (vanilla JS, no frameworks; Genesis tokens per genesis-DESIGN.md:
// indigo #6366F1 on #FAFAFA, General Sans/DM Sans/JetBrains Mono with system
// fallbacks when the laptop is offline). Mirrored by config-sources.html. ──
static const char CONFIG_HTML[] = R"HTML(<!DOCTYPE html><html lang=en><head>
<meta charset=utf-8>
<meta name=viewport content='width=device-width,initial-scale=1'>
<title>Price Sources</title>
<link rel=stylesheet media=print onload="this.media='all'" href="https://api.fontshare.com/v2/css?f[]=general-sans@700&display=swap">
<link rel=stylesheet media=print onload="this.media='all'" href="https://fonts.googleapis.com/css2?family=DM+Sans:wght@400;700&family=JetBrains+Mono&display=swap">
<style>
:root{--pri:#6366F1;--pri2:#4F46E5;--mut:#9C9C9C;--bg:#FAFAFA;--surf:#FFFFFF;--txt:#0A0A0A;--txt2:#6B6B6B;
--bd:#E8E8EC;--ok:#059669;--err:#EF4444;--errt:#DC2626}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--txt);font:400 15px/1.55 'DM Sans',system-ui,-apple-system,'Segoe UI',sans-serif}
h1,.brand{font-family:'General Sans','DM Sans',system-ui,sans-serif;font-weight:700;letter-spacing:-.03em}
nav{position:sticky;top:0;z-index:5;height:56px;display:flex;align-items:center;gap:16px;padding:0 24px;
background:#FAFAFAD9;backdrop-filter:blur(12px);-webkit-backdrop-filter:blur(12px);border-bottom:1px solid var(--bd)}
.brand{font-size:18px;white-space:nowrap}
#msg{flex:1;min-width:0;font-size:13px;color:var(--txt2);text-align:right;line-height:1.3}
#msg.err{color:var(--errt)}#msg.ok{color:var(--ok)}
.wrap{max-width:1120px;margin:0 auto;padding:32px 24px 64px}
h1{font-size:32px;line-height:1.1;margin:0 0 4px}
p.sub{margin:0 0 24px;color:var(--txt2);font-size:15px}
.row{background:var(--surf);border:1px solid var(--bd);border-radius:12px;padding:8px 12px;margin:0 0 8px;
transition:transform .2s,box-shadow .2s}
.row.active{border-color:#C7C7D1}
.row:hover{transform:translateY(-2px);box-shadow:0 8px 30px rgba(0,0,0,.08)}
.line{display:flex;align-items:center;gap:8px}
.cols{display:flex;gap:8px;padding:0 12px;margin:0 0 4px;font-size:11px;letter-spacing:.06em;text-transform:uppercase;color:var(--txt2)}
.cols span:nth-child(1),.cols span:nth-child(2){width:20px}.cols span:nth-child(3){width:140px}.cols span:nth-child(4){flex:1}
.logo{width:20px;height:20px;flex:none;border-radius:4px;object-fit:cover}
span.logo{display:grid;place-items:center;background:#F3F4F6;color:var(--txt2);font:700 11px 'DM Sans',system-ui,sans-serif}
.line .title{width:140px;flex:none}.line .url{flex:1;min-width:120px}
.line input[type=text]{height:32px;padding:4px 10px}
.line .pick{min-height:32px;gap:0}.line .pick span{display:none}
button.sq{width:32px;padding:0}
.line .chip{max-width:150px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;padding:2px 10px}
.top{display:flex;gap:12px;flex-wrap:wrap;align-items:flex-end}
.f{display:flex;flex-direction:column;min-width:0}.f.t{width:160px}.f.grow{flex:1;min-width:220px}
.f label,.adv label{font-size:11px;letter-spacing:.06em;text-transform:uppercase;color:var(--txt2);margin-bottom:6px}
input[type=text]{height:40px;padding:10px 14px;background:var(--surf);color:var(--txt);border:1px solid var(--bd);
border-radius:6px;font:400 14px 'DM Sans',system-ui,sans-serif;width:100%;transition:border-color .2s,box-shadow .2s}
input[type=text].code{font:400 13px 'JetBrains Mono',ui-monospace,Menlo,monospace}
input[type=text][readonly]{background:var(--bg);color:var(--txt2);cursor:not-allowed}
input[type=text][readonly]:focus{border-color:var(--bd);box-shadow:none}
input[type=text]::placeholder{color:var(--mut)}
input[type=text]:focus{outline:0;border-color:var(--pri);box-shadow:0 0 0 3px rgba(99,102,241,.12)}
.acts{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-top:16px}
.acts .sp{flex:1}
button{height:32px;padding:0 12px;border-radius:6px;border:1px solid transparent;background:transparent;color:var(--txt);
font:700 13px 'DM Sans',system-ui,sans-serif;cursor:pointer;transition:transform .2s,box-shadow .2s,background .2s,color .2s,border-color .2s}
button:hover:not(:disabled){transform:translateY(-1px)}
button:focus-visible,.pick:focus-within{outline:2px solid var(--pri);outline-offset:2px}
button:disabled{color:var(--mut);cursor:not-allowed}
button.ghost{color:var(--txt2)}button.ghost:hover:not(:disabled){background:var(--bg);color:var(--txt)}
button.sec{border-color:var(--bd)}button.sec:hover:not(:disabled){background:var(--bg);border-color:var(--mut)}
button.primary{height:38px;padding:0 16px;background:var(--pri);color:#fff;white-space:nowrap}
button.primary:hover:not(:disabled){background:var(--pri2);box-shadow:0 4px 12px rgba(99,102,241,.35)}
button.danger{color:var(--errt);border-color:var(--err)}
button.danger:hover:not(:disabled){background:#EF444410}button.danger:disabled{border-color:var(--bd)}
button.add{width:100%;max-width:220px;height:44px;border:1px dashed var(--mut);color:var(--txt2)}
button.add:hover{border-color:var(--pri);color:var(--pri);background:transparent}
.pick{display:inline-flex;align-items:center;gap:8px;min-height:40px;cursor:pointer;border-radius:6px;font-size:13px;color:var(--txt2)}
.pick input{appearance:none;-webkit-appearance:none;margin:0;width:20px;height:20px;border-radius:9999px;background:#E5E7EB;
display:grid;place-content:center;cursor:pointer;transition:background .2s}
.pick input:checked{background:var(--pri)}
.pick input:checked:before{content:"";width:8px;height:8px;border-radius:9999px;background:#fff}
.pick input:checked+span{color:var(--pri)}
.chip{font-size:12px;padding:4px 12px;border-radius:9999px;background:#F3F4F6;color:var(--txt2);font-weight:700}
.chip:empty{display:none}.chip.ok{background:#10B98120;color:var(--ok)}.chip.err{background:#EF444418;color:var(--errt)}
.adv{display:none;margin-top:8px;padding-top:12px;border-top:1px solid var(--bd)}
.adv.open{display:grid;gap:12px 16px;grid-template-columns:repeat(auto-fit,minmax(220px,1fr))}
.adv .f.wide{grid-column:1/-1}
.adv small{color:var(--txt2);font-size:12px;margin-top:4px}
@media(pointer:coarse){.line input[type=text]{height:44px}button.sq{width:44px}button{height:44px}button.primary{height:44px}.pick{min-height:44px}input[type=text]{height:44px}}
@media(max-width:860px){.cols{display:none}.line{flex-wrap:wrap}.line .title{width:calc(100% - 56px)}.line .url{flex:1 0 100%;order:5}}
@media(max-width:520px){nav{padding:0 16px}.wrap{padding:24px 16px 48px}.f.t{width:100%}.row{padding:16px}.brand{font-size:16px}}
@media(prefers-reduced-motion:reduce){*{transition:none!important}.row:hover,button:hover{transform:none!important}}
</style></head><body>
<nav><span class=brand>Price Sources</span><span id=msg role=status aria-live=polite></span>
<button class=primary onclick="save()">Save &amp; Apply</button></nav>
<div class=wrap>
<h1>Price sources</h1><p class=sub>Pick, reorder, or add keyless APIs.</p>
<div class=cols aria-hidden=true><span></span><span></span><span>Title</span><span>URL</span></div>
<main id=rows></main>
<button class=add onclick="addSource()">+ Add source</button>
</div>
<script>
let srcs = [], active = 0;
// Built-in exchange icons (40px PNG, shown at 20px), matched on the URL.
const LOGOS = {
   "binance": "data:image/png;base64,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",
   "kraken": "data:image/png;base64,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",
   "bybit": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAACgAAAAoCAYAAACM/rhtAAAAAXNSR0IArs4c6QAAAERlWElmTU0AKgAAAAgAAYdpAAQAAAABAAAAGgAAAAAAA6ABAAMAAAABAAEAAKACAAQAAAABAAAAKKADAAQAAAABAAAAKAAAAAB65masAAAEH0lEQVRYCe1ZzW8TRxT/7YftJE4RspxKzcE9FKpKlUojtSlpQXCIcmoOUS498aEKBIf8G/0HInoI4PSQ3nJ0D61UKWm+K4pL1ZwaAgIBhyCLgDDxx+72/SYeGG+C7ZYm3kp5ktcz8+a999s3s/ObnbVgSCqVOiTVAcD52rJwIgiCdwz1nhUl1qMgsH4BvKwEWS4UCk91MEsX0un0+74PdvhCt7Xpf8FxrPMbGxt/Mb7DS09Pz1EBN2VZlmSvvSIYMr4f9Hd3J2eKxWJBMph+K5WyfpI0H5chbS+6WnQBCYEiQx0MWTLvhgD7x0ggC4HwPH/I6ezs/kbaPwzpIlG1bce1JZunI4FmFxCW5Z+yZd69vYsuEk0yD3vtSCBpACLyAN0G4P8zlS+rl17BbFnYZN63LPsCsDsRwBVKILBiCah4rSPcc4CuTKKvPt9C37tVBfL6TAd+vR0DM9mK7DlA2w5w6oMyvvykAsSAn1fjWFkTaP8WIGlG/0h9vpC0Frbb9vZzFdaxnXpKWFeuWqiWAVfmovfKneqr7Wijf0pRu9Rl0PM89PV9jIsXL6Crqwtra7cxPj6OJ082VfCBgeO4fPkSqtUqbtz4DdeuXVflUqmkbE6ePKHczs3NY2LiKhKJhBmrriw0hsOHD2FsbAxHjrwH2Rgom3z+dziO2sOo/nUAeQe9vb0YHR1FPB7HrVt/iNGEujP2zmQyGB4eVoYMns1OqnKlUkF//6cYGRlRdQK+cuXbhgCDwFf6wcFBHDv2EcrlMnK5H3DzZl750Jcd6yBBMpMUc3hZp05LWGfWzbLu/7p/3ZcxTf+6/w6AWhGV/wOAbzoSBxn8X2SQtOZwrORXW8tbxl23DrZs9Q86er6FpbUYyCYxJ8D9x2QcWbJa9LEPAIHsTCeyAopEyK0XMxpivNfC3QGQNNPR0aEMyBaaX9lgUhCZxpR4XHYCNTHLbCKo3VJG35oOGdP0X3OFOoA0uHfvPqamvheQCdy5cxcvXmwpkNStr69jenpaMUw+n3/JNLFYDPPzC1Lfdru4uAC2NRL6o+9cLofV1T+xtVVSsdluirwXp+umg+u6aqNgyzhwU/D8efElBTFoMplUdfIvCZ5CiuLmQmeVvEpdOJgZmGXqk8kuMKacJigbxjRlB0AG0/xIB3p7RaNGOtpoLg3bmQHDZdNOb73MPnVDTAWd7zYXmunMGzEDNCs3sztgkmYZbKaXow/rUbNO7dLLbHsgRx+YbReA5nHtWZmD3mTzju3pIUvOd3ahYC/Js7vIpzcqso3FWtrctJclg4+fCbudlTVsJQogiUGm3bJgOqOwMWuy6hfkTHhWVvM+qWbanMk5OUQ/J4fofL2vf7/nZwh5ufrMcdzzcnh4Wu5kvz5DPAwCe9bzqpOSuRXzM8TfmyGXloNBweMAAAAASUVORK5CYII=",
   "bitget": "data:image/png;base64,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",
   "gateio": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAACgAAAAoCAYAAACM/rhtAAAAAXNSR0IArs4c6QAAAERlWElmTU0AKgAAAAgAAYdpAAQAAAABAAAAGgAAAAAAA6ABAAMAAAABAAEAAKACAAQAAAABAAAAKKADAAQAAAABAAAAKAAAAAB65masAAAHIElEQVRYCcVZ3W9cxRU/Z+5d767X67XX8cbeBCdxXOMGkgKpKhRFlfsSBFIrS9QRKVZVURXUFgke+wKE/wC1EjxUpVgoaiCoeaiiVmmrIkVtWgQvCaZQ29gN8Uccx876K3t378zpb3bjOCF7Jw6ym5H3a+bMmd85c87vzFwz3WXb2TuWCFvTLXEpP2WYHmWj9xFzjomboKognNjx+Yls4S7VRor7kSM3D/SL162+eERr/ydC8kDCBB1GUYpF1bHy6oTII8H7JjQ3wN6/+R2ph9O+mn1Ca68XEA4ScZswNXEFD97wx5sAbFVlNMD+obqcv6M5ppe7yJhnSPjbzBQtv6pxgz9rL/isxO6/MrtPlxd+ABcdFuJtm+omh1G3A9wPcIWJvlCpl+G1+7CD6c3cQge2ytCtAPd/GOvumn4oNOolxFY3JGIAdy/xrcWUpQ/VmskZXTwCTB3Y2hhe9xScdeGaB+tTTSLlnkrMiTQyWsXH7rcS/FtkkdAQhYp57uoP/97e8sZgg3vaCpWKW4uL287NEx/F1OhWBQg64YQ+6IkMCPM2JzTLd8xGjCwrRR+ToT9DftxjuhjsnZn0Him8RwGno5e0+9IQNnDhnzTV/sIi0axLtgKwe2vPw0abx5CtT7iEK2NMARBOxGL8i+ml5F+alzPXUpfJDCU+ksxLHzQkKZUXloxLDwuHIavtxkt7Ljk7VgGotaBC8EHsKeLO0cRMManjopPHFoOVfxdONa3cXNPU9neNFFcUDMDL0aDEyqQgsuwQs0NqZ98Yaqh5EN/bImVR3zBWgAG/E6NPcyozPPmH/Eqk/AYO+EYSeY/MDixui33NhlxG6TUXSOLHuF6NjBzjhZqCm9Dpx2KEuOOkU7fQNeWrXxYW9GeXft96p11xqrrbQWXYPIZJLoAa2Tq+XDInL51u+7+Cs8YoJbwPn3X2R0RbBPW8nSxuW4oY39RuBaJtxAoOUpZQkYyOzHzkJNTNQom1KeEGyKFIaZI6998TgGulLtIFog01TtCJVy3VuNs8KlcyUaiykkuUQy5LIP/Y0tjZP1d0Sa4DoGv6rWPzu58rNM+9a2Pa2cJh328/9o2H9FTiFEkx5xJeB0COiSz1UO8rk/S+u7Dbheazh28uLrXX7hW/veViHDXdlsSosojiRouIQbkKocj4wnb5LN52av3EXb5qQ6nZ25Uc8Yzx7sfaDvawsU+TCgBmkCiRAFE2fZy8du+8vGfDAK74KY8UPwj6ctR+0Th0XFSi1HmUslJNUyudksZWDFxrHrV0tCHNhJwiJd+CMssgUS1EFRmzRH0WJIgjVGRjMWZLxk8PbPnep85zXqSGmwY6+0cz9Wn6uTHSiXVdx61rRvFpVTT6Hcy/UwlLatIvNPqZnq6nr3xlT3b1T7UmKbMfd+oX8STCVV5t6SiSnz6jYo3lWRJzASRnk6Vmw4kZxnKOWI7ISnDgq4C04HCUPhCY0veRHBlodFQvmmbRQxK/XFDjb+0q4uw4BGTTNdFVOqFLJIFT11M4ih6SZe9r2ceH1+nJowpknPGFHiDSh5CPfdHrVEcQU/8FprMWW4UHPY9/bULL/9KJhIhOfVbtkPkZxVaezNalX0t8d/JtldDLiaWiGZkpGEovVqvN5Zyijj28VV/yGxKYw8FAmegZnE1aYakrMTBMgbB3xqPYbyzcqptxadqV637cM4ynCDTgtPD6pcmIFH2mMTH0ASjjnCL9GbGHOxCUsslro/Ka9W7wSZ8x3IIwidsRe2Vy6YfEG0zlk8MnfvtXoqN4gHa9VY7+KtnjK/2eEcqv79oJMiUJcO0sw1Q4iat8KoIdJQ86sENcD1B35lAR0CJNYmsPhani55XQA7YbaX61rS9sbsoFJGE9Kgee+VmLnYFsTVOwsA6OwbaB24jsfbgBv+sBzm6lDZcbTsD3qGYNm2WWt8Kw9Kfx47tunD3XLHv/O+FYmJs1JjlIyoxggvVINaai1G5MPzbMXv7Nx5rjg+OxnZUwWVVdwzpRe45Mfz0oyyCEujDZPjxaM2R15gZ8Qrdmklm8hsRP/mj0ePbil51SY2E2n4RnPvU59rSQeh2niakNwFJTBarYMML1dePFfzp6/FcTXwZnJ9Xw4HVdyOyt930zmywHu/yw9DyS4TDEoymoJoSITlAJ+PRNY2JvsilcGJ3/Yo4QYrWkbyTJbYPjg2Y5eyho2pJfVEF5CaZMs2EPCWC58w4Ph27TVuU3kgnw3DlW5qTSsVPi+ec79uYXkLE1wVkt0R68ZQ3h7v4reWPKP0YlOAA62GtAuMh2ZDAe04FZoQnhskonMAVnTHhdY6wkrMu4nc3g9zmw4L98SrzznxMtk7W29JZl1w9wbVqFL3W8zY+rgybUj4Jo7L8hWllJFt6plj+mBZww58DpMwB9Xnl0Ngj0H72snlvltzWN7m//A4bIt0JNFibTAAAAAElFTkSuQmCC",
   "bitkub": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAACgAAAAoCAYAAACM/rhtAAAAAXNSR0IArs4c6QAAAERlWElmTU0AKgAAAAgAAYdpAAQAAAABAAAAGgAAAAAAA6ABAAMAAAABAAEAAKACAAQAAAABAAAAKKADAAQAAAABAAAAKAAAAAB65masAAAEw0lEQVRYCe1WXUwcVRQ+996ZJV3qT2hsbBNaiT7ZxJgYa+pPhJQFy+5QH8Q0xmK7O7tEmlbizwNNQQSNNmqrbUJD2I2k2FhcUyLsIruslGqi8fdFow8++KL2wQctLLC7M/dez2xcMl0HFkx8cuZh7t93zvnmO+feOwDu4yrgKuAq4CrgKuAq4KSAf0bv8meCDU5r9rnAbGivlg422ec20qcbAZewrRk9onjYaUrYSGA6tLs079hy+gLxKO9omfC9jusVJjdMUEuHOoDSQVEQQCjdQRQW92f0h5zi1F/uU6SQm6lH2Q4Sxv4NyQ0R1GbCR4lCz0kJTGJEKZAkIzsokLF96dAD5STnGvpMIDAl8hyISuuklPFAJrinHLfWeN0EtUyoExh5G4DgAwUiZTsIeA8JIEm6TWH0Qksqcl95MGFuepMb5hAI/CqV7STALrTM/hNXblcar4tgIB16hjB2Bo0ISMnNvOyYbIqN5kUuLA1+iVBipXsnJSKupcMP98m+Fb8ftZzNL6q8S3A+jOkGqtA6JuRFbSb4YInEWu2Ko9VAWHM6knsLM8pQOlNKcmRq3/CIhU83jy5Cjh7kBr+IxEGt9tQKIga/mfutxu5vrmEkxw3vUcHlKKYZsExuQ9nP+2f1e+w4pz4maPWndUZ/GhR6VgokxygKZkYSj0SLjqkg3Vh/38//rrwBt2zNVZu/tlNGdht5Gbth4c9v44/H+f5UZ61QzF5J5DzPLb0EUJOn6vIZymjEUl2Y/Gcg8kBib+zL1Vg4E8SP1Gb0buJhA9KUFLdDDrPz1JRv+P36y52bq7nxBR4zd2K6wFwsdE/6oq+VB0ClCKb7iuJVcIcTMHLm6aRv+Nk9n7Vt2pK96XX8uCMWSW6IX4DCE8nG6KflPqyxY4rbfmhT0eetmFJcR7a4KRQi/yg62IpvIbw4bWXVaqqK8w4vScl2q+4sIPrYZkE+vz++jBX7NRpiNRdrcguRUOdgXpxyJBjfFS+gKsfMZaMf6wWB5EZJ6bg2fXj/3K7BLEZ7ThjmjyJnjBcWlHMl59pkxKul9Lr68UM348ehCekUhvgOa/SKCvCihQtMB8PEQ4ZwU+FBAFk8qtoTvuj5ko/y1jnFNlRLKnxCraIDApVA8BI3+aFkUyxugxS7j34cuV1SGOWmuAuPk5+MvOiZah5O2HEtKf2YotJTgFeQNMUCl/TglG/oQzumvO+ooB2EQV42C+ZJq14wWV5KyLut6XCrHWP1+RJcxV36CfMo1ajw3ZRBPJDSHyvh/Cm8Hi1yeBAKi5yQHZXIWbYVFSwFCKRCA6xKOYEk8KYjWWmaByZ8sWRpvdTiPd2D119/sfYIyXLEYSprVI8SRYzHIoflF0w0Rj8o2azVrpsgljTxp8OnWBXrKgbnYhGI2TDZOPJVeQAk2Q8K67E2gUSpcJ1QleHVKOfRTSTRODRWbrPauGKKVwyx6L3Xrj3P/043/gBUE6kGV9ZtnYnGaC8UzFfxKEFq+DCKZ57ICkEOb4Sc5XL9BBFsHb5JX+1xTNtJK7gkcNXG67ruRFPsOBR4r1JVVG4RI7UnfUOXrgP9Z4NiuvVXmqdDd1SKoaX1fvwde7ISzl13FXAVcBVwFXAV+J8q8BfJEPv43kZdKgAAAABJRU5ErkJggg==",
 "bitstamp": "data:image/png;base64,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"
  };
// Only built-in (locked) sources get a brand logo; user-added ones always get
// a letter tile from the first character of the title (kept live in render()).
function initial(t) { return (t || '').trim().charAt(0).toUpperCase() || '?'; }
function logo(s) {
  const k = s.locked && Object.keys(LOGOS).find(k => (s.url || '').toLowerCase().includes(k));
  if (k) return `<img class=logo src="${LOGOS[k]}" alt="" width=20 height=20>`;
  return `<span class=logo aria-hidden=true>${esc(initial(s.title))}</span>`;
}

function esc(v) {
  return String(v).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/"/g,'&quot;');
}
function field(cls, ph, val, extra) {
  return `<input type=text class="${cls}${extra||''}" placeholder="${ph}" value="${esc(val)}" autocomplete=off spellcheck=false>`;
}
function adv(i, lbl, cls, ph, val, hint, wide) {
  return `<div class="f${wide?' wide':''}"><label for="${cls}${i}">${lbl}</label>
    <input type=text id="${cls}${i}" class="${cls} code" placeholder="${ph}" value="${esc(val)}" autocomplete=off spellcheck=false>
    ${hint?`<small>${hint}</small>`:''}</div>`;
}

function render() {
  const rows = srcs.map((s, i) => `
    <section class="row${i===active?' active':''}" data-i="${i}">
      <div class=line>
        <label class=pick title="Use as active source"><input type=radio name=active ${i===active?'checked':''} onchange="setActive(${i})"
          aria-label="Use ${esc(s.title)} as the active source"><span>Active</span></label>
        ${logo(s)}
        ${field('title','Title', s.title).replace('<input ','<input aria-label=Title '+(s.locked?'readonly title="Built-in source" ':''))}
        ${field('url','https://...', s.url, ' code').replace('<input ','<input aria-label=URL '+(s.locked?'readonly title="Built-in source" ':''))}
        <button class=sec title="Advanced paths" aria-label="Advanced paths" aria-expanded=false onclick="toggleAdv(${i},this)">Adv</button>
        <button class=sec onclick="test(${i})">Test</button>
        <span class=chip id="test${i}" role=status></span>
        ${s.locked?'':`<button class="danger sq" aria-label="Remove" title="Remove" ${srcs.length<=1?'disabled':''} onclick="remove(${i})">&times;</button>`}
      </div>
      <div class="adv" id="adv${i}">
        ${adv(i,'Price path (required)','pPrice','lastPrice, or result.XBTUSDT.c.0', s.pPrice,'Dotted path into the JSON response.',true)}
        ${adv(i,'Change % path','pChange','optional', s.pChange,'')}
        ${adv(i,'Open price path','pOpen','optional', s.pOpen,'Derives change % when Change % path is empty.')}
        ${adv(i,'24h high path','pHigh','optional', s.pHigh,'')}
        ${adv(i,'24h low path','pLow','optional', s.pLow,'')}
      </div>
    </section>`).join('');
  document.getElementById('rows').innerHTML = rows;
  // Re-bind plain <input> edits back into the model (delegation avoids one
  // oninput handler per field).
  document.querySelectorAll('.row').forEach(row => {
    const i = +row.dataset.i;
    row.querySelectorAll('input[type=text]').forEach(inp => {
      const cls = inp.className.split(' ')[0];
      inp.oninput = () => {
        srcs[i][cls] = inp.value;
        if (cls === 'title') {
          const t = row.querySelector('span.logo');
          if (t) t.textContent = initial(inp.value);
        }
      };
    });
  });
}

function setActive(i) {
  active = i;
  document.querySelectorAll('.row').forEach(r => r.classList.toggle('active', +r.dataset.i === i));
}

function toggleAdv(i, btn) {
  const open = document.getElementById('adv'+i).classList.toggle('open');
  btn.setAttribute('aria-expanded', open);
}

function remove(i) {
  if (srcs.length <= 1 || srcs[i].locked) return;
  srcs.splice(i, 1);
  if (active >= srcs.length) active = srcs.length - 1;
  else if (active > i) active--;
  render();
}

function addSource() {
  srcs.push({title:'New source', url:'https://', pPrice:'', pChange:'', pHigh:'', pLow:'', pOpen:''});
  render();
  const r = document.querySelectorAll('.row'); r[r.length-1].scrollIntoView({behavior:'smooth',block:'center'});
}

function setMsg(text, cls) {
  const m = document.getElementById('msg');
  m.textContent = text;
  m.className = cls || '';
}

function setTest(el, text, cls) { el.textContent = text; el.className = 'chip' + (cls ? ' ' + cls : ''); }

async function test(i) {
  const el = document.getElementById('test'+i);
  setTest(el, 'testing...');
  try {
    const res = await fetch('/api/test', {method:'POST', body: JSON.stringify(srcs[i])});
    const text = await res.text();
    if (!res.ok) { setTest(el, '✗ ' + text, 'err'); return; }
    const data = JSON.parse(text);
    setTest(el, '✓ ' + data.price, 'ok');
  } catch (e) {
    setTest(el, '✗ ' + e.message, 'err');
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
  // send_P streams straight from flash — send() would first copy the (now
  // ~28KB, logo data URIs included) page into a heap String.
  server.send_P(200, "text/html", CONFIG_HTML, sizeof(CONFIG_HTML) - 1);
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
    o["locked"] = sourcesDefaultByUrl(gSrc[i].url) != nullptr;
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

  // Built-in sources are locked: all must still be present (matched by url,
  // so re-pointing one counts as removing it), and a built-in's title must
  // be unchanged. Checked on the staged copy, before anything is persisted.
  for (int d = 0; d < sourcesDefaultCount(); d++) {
    const SourceCfg* def = sourcesDefaultAt(d);
    bool found = false;
    for (int k = 0; k < count; k++) {
      if (strcmp(staged[k].url, def->url) != 0) continue;
      found = true;
      if (strcmp(staged[k].title, def->title) != 0) {
        server.send(400, "text/plain", "built-in source titles can't be changed");
        free(staged);
        return;
      }
      break;
    }
    if (!found) {
      server.send(400, "text/plain", "built-in sources can't be removed or re-pointed");
      free(staged);
      return;
    }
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
