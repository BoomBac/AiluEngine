from __future__ import annotations

import argparse
import http.server
import sys
import urllib.error
import urllib.request

import truststore

truststore.inject_into_ssl()

upstream_url = "https://api.trycloudflare.com/tunnel"


class QuickTunnelProxyHandler(http.server.BaseHTTPRequestHandler):
    opener: urllib.request.OpenerDirector

    def log_message(self, format_string: str, *args: object) -> None:
        return None

    def do_POST(self) -> None:
        if self.path != "/tunnel":
            self.sendJson(404, b'{"success":false}', "application/json")
            return
        content_length = int(self.headers.get("Content-Length") or "0")
        request_body = self.rfile.read(content_length) if content_length > 0 else b""
        headers = {
            "Content-Type": self.headers.get("Content-Type", "application/json"),
            "User-Agent": self.headers.get("User-Agent", "cloudflared"),
        }
        upstream_request = urllib.request.Request(upstream_url, data=request_body, headers=headers, method="POST")
        try:
            with self.opener.open(upstream_request, timeout=40) as response:
                status_code = response.status
                response_body = response.read()
                content_type = response.headers.get("Content-Type", "application/json")
        except urllib.error.HTTPError as exc:
            status_code = exc.code
            response_body = exc.read()
            content_type = exc.headers.get("Content-Type", "application/json")
        except Exception as exc:
            status_code = 502
            response_body = f'{{"success":false,"errors":[{{"code":0,"message":"upstream proxy error: {type(exc).__name__}"}}]}}'.encode("utf-8")
            content_type = "application/json"
        print(f"forwarded status {status_code}", flush=True)
        self.sendJson(status_code, response_body, content_type)

    def sendJson(self, status_code: int, body: bytes, content_type: str) -> None:
        self.send_response(status_code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main() -> None:
    parser = argparse.ArgumentParser(description="Loopback forwarder for Cloudflare Quick Tunnel provisioning through an HTTP proxy.")
    parser.add_argument("--proxy-url", required=True, help="HTTP proxy URL used to reach api.trycloudflare.com")
    args = parser.parse_args()
    proxy_url = args.proxy_url.strip()
    proxy_handler = urllib.request.ProxyHandler({"http": proxy_url, "https": proxy_url})
    QuickTunnelProxyHandler.opener = urllib.request.build_opener(proxy_handler)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), QuickTunnelProxyHandler)
    port = server.server_address[1]
    print(f"READY {port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    sys.exit(main())
