#pragma once

// Laptop-facing "Configure sources" web app: entered from the Price source
// picker's "Configure sources..." row, it serves a single self-contained
// HTML page (add/edit/reorder/remove/test price sources, Save & Apply) over
// the board's EXISTING Wi-Fi (STA) connection — unlike wifi_portal.* there's
// no SoftAP/DNS here, the board never disconnects, and nothing reboots.
// Deliberately no auth, same tradeoff class as wifi_portal's open SoftAP and
// net_http.cpp/net_price.cpp's tls.setInsecure(): LAN-only, only up while
// the user has deliberately entered Page::PRICE_CFG (see AGENTS.md).

// Starts the web server. Call once when entering Page::PRICE_CFG. Caller is
// responsible for releasing the price-poll TLS session (fetchPriceRelease())
// beforehand — one mbedTLS session at a time, same discipline as
// wifi_portal.h's Start (that's a net_price.* concern, not this module's).
void priceCfgStart();

// Services the HTTP server; call every loop() pass while Page::PRICE_CFG is
// active.
void priceCfgLoop();

// Stops the web server. Call when leaving Page::PRICE_CFG (DONE button).
// Never forces a reboot — whatever was last saved (or nothing, if the user
// never hit Save & Apply) is simply what's in effect afterwards.
void priceCfgStop();
