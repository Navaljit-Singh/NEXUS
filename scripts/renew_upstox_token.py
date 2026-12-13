#!/usr/bin/env python3
"""Renew the Upstox access token and write .upstox_token.

Run this from Windows, in the NEXUS directory, after 3:30 AM:

    python scripts/renew_upstox_token.py

It reads upstox.api_key, api_secret, and redirect_uri from
configs/nexus_config.json, opens the Upstox login page, and waits for
the browser to hit the redirect URL. Approve the login in the browser.
The secret and the access token are not printed.
"""

from __future__ import annotations

import json
import subprocess
import sys
import webbrowser
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from urllib.parse import parse_qs, quote, urlparse

ROOT = Path(__file__).resolve().parents[1]
CONFIG_PATH = ROOT / "configs" / "nexus_config.json"
TOKEN_PATH = ROOT / ".upstox_token"
BODY_PATH = ROOT / ".upstox_body"
TOKEN_URL = "https://api.upstox.com/v2/login/authorization/token"
LOGIN_URL = "https://api.upstox.com/v2/login/authorization/dialog"
WAIT_SECONDS = 180


def load_upstox() -> dict:
    cfg = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
    upstox = cfg.get("upstox", {})
    api_key = str(upstox.get("api_key", "")).strip()
    api_secret = str(upstox.get("api_secret", "")).strip()
    redirect_uri = str(upstox.get("redirect_uri", "")).strip()
    if not api_key or api_key.startswith("YOUR_") or not api_secret or api_secret.startswith("YOUR_"):
        raise SystemExit("Put the real Upstox API key and secret in configs/nexus_config.json first.")
    if not redirect_uri:
        raise SystemExit("upstox.redirect_uri is empty.")
    return {"api_key": api_key, "api_secret": api_secret, "redirect_uri": redirect_uri}


def wait_for_code(redirect_uri: str) -> str:
    parsed = urlparse(redirect_uri)
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or 80
    path = parsed.path or "/"
    received: dict[str, str] = {}

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self) -> None:  # noqa: N802
            request = urlparse(self.path)
            if request.path != path:
                self.send_response(404)
                self.end_headers()
                return
            code = (parse_qs(request.query).get("code") or [""])[0]
            received["code"] = code
            body = b"Upstox login received. You can close this tab."
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, fmt: str, *args) -> None:
            return

    try:
        server = HTTPServer((host, port), Handler)
    except OSError as exc:
        raise SystemExit(f"Cannot listen on {redirect_uri}: {exc}") from exc

    server.timeout = WAIT_SECONDS
    print(f"Waiting up to {WAIT_SECONDS}s for the Upstox redirect...")
    server.handle_request()
    server.server_close()
    code = received.get("code", "").strip()
    if not code:
        raise SystemExit("No authorization code arrived. Approve the Upstox login and run this again.")
    return code


def exchange(upstox: dict, code: str) -> str:
    body = (
        f"code={quote(code, safe='')}"
        f"&client_id={quote(upstox['api_key'], safe='')}"
        f"&client_secret={quote(upstox['api_secret'], safe='')}"
        f"&redirect_uri={quote(upstox['redirect_uri'], safe='')}"
        f"&grant_type=authorization_code"
    )
    BODY_PATH.write_text(body, encoding="utf-8")
    try:
        result = subprocess.run(
            [
                "curl.exe",
                "-sS",
                "-X",
                "POST",
                TOKEN_URL,
                "-H",
                "Accept: application/json",
                "-H",
                "Content-Type: application/x-www-form-urlencoded",
                "-H",
                "User-Agent: Mozilla/5.0",
                "--data",
                f"@{BODY_PATH}",
                "-w",
                "\nHTTP_STATUS:%{http_code}",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
    finally:
        BODY_PATH.unlink(missing_ok=True)

    output = (result.stdout or "").strip()
    status = 0
    payload = output
    if "HTTP_STATUS:" in output:
        payload, _, status_text = output.rpartition("HTTP_STATUS:")
        payload = payload.strip()
        status = int(status_text.strip() or "0")
    if result.returncode != 0:
        raise SystemExit(f"curl failed: {(result.stderr or '').strip()}")

    try:
        data = json.loads(payload) if payload else {}
    except json.JSONDecodeError as exc:
        raise SystemExit(f"Upstox returned a non-JSON response (HTTP {status}).") from exc

    token = str(data.get("access_token", "")).strip()
    if status != 200 or not token:
        errors = data.get("errors") or []
        message = errors[0].get("message") if errors and isinstance(errors[0], dict) else data.get("title") or "token exchange failed"
        raise SystemExit(f"Upstox rejected the login code: {message}. Open the login page again; each code works once.")
    return token


def main() -> None:
    upstox = load_upstox()
    login = (
        f"{LOGIN_URL}?response_type=code"
        f"&client_id={quote(upstox['api_key'], safe='')}"
        f"&redirect_uri={quote(upstox['redirect_uri'], safe='')}"
    )
    print("Opening the Upstox login page. Approve it in the browser.")
    webbrowser.open(login)
    code = wait_for_code(upstox["redirect_uri"])
    token = exchange(upstox, code)
    TOKEN_PATH.write_text(token, encoding="utf-8")
    print("Saved a new access token to .upstox_token. It expires at 3:30 AM.")
    print("In WSL:")
    print("  export UPSTOX_ACCESS_TOKEN=$(cat /mnt/d/NEXUS/.upstox_token)")
    print("  ./build/debug/nexus_engine --config configs/nexus_config.json --env paper")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(1)
