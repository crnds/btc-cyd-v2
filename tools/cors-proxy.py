#!/usr/bin/env python3
"""Local CORS proxy for simulator.html / config-sources.html (dev only).

Some price APIs (MEXC, ...) send no Access-Control-Allow-Origin header, so a
browser can't read them directly, and public CORS proxies are unreliable.
Run:  python3 tools/cors-proxy.py      (listens on 127.0.0.1:8799)
Pages call  http://127.0.0.1:8799/?url=<https url>  as a fallback.
GET only, https only, public hosts only, localhost only.
"""
import ipaddress, socket, sys, urllib.parse, urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = 8799
MAX_BYTES = 1 << 20


def public_host(host):
    try:
        infos = socket.getaddrinfo(host, 443, proto=socket.IPPROTO_TCP)
    except OSError:
        return False
    return all(ipaddress.ip_address(i[4][0]).is_global for i in infos)


class Handler(BaseHTTPRequestHandler):
    def _send(self, code, body=b"", ctype="text/plain"):
        self.send_response(code)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_OPTIONS(self):
        self._send(204)

    def do_GET(self):
        q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        url = (q.get("url") or [""])[0]
        u = urllib.parse.urlparse(url)
        if u.scheme != "https" or not u.hostname:
            return self._send(400, b"https url required")
        if not public_host(u.hostname):
            return self._send(403, b"non-public host refused")
        req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                self._send(r.status, r.read(MAX_BYTES), r.headers.get("Content-Type", "application/json"))
        except Exception as e:
            self._send(502, str(e).encode()[:200])

    def log_message(self, fmt, *a):
        sys.stderr.write("proxy: " + fmt % a + "\n")


if __name__ == "__main__":
    print(f"CORS proxy on http://127.0.0.1:{PORT}  (Ctrl-C to stop)")
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
