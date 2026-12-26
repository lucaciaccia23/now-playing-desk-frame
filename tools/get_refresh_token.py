#!/usr/bin/env python3
"""
Spotify authorisation for the frame, from a PC.

Use this if you have not deployed the relay (see relay/README.md). It prints
two lines to paste into include/config.h before you flash. Spotify expires the
token after 180 days, so you will need to run it again.

    python tools/get_refresh_token.py
"""

import base64
import datetime
import hashlib
import http.server
import json
import secrets
import sys
import threading
import urllib.error
import urllib.parse
import urllib.request
import webbrowser

# Spotify rejects "localhost" here, so this must stay 127.0.0.1 and match the
# dashboard exactly.
PORT = 8888
REDIRECT_URI = f"http://127.0.0.1:{PORT}/callback"

# Read-only. The frame never controls playback, so it never asks to.
SCOPES = "user-read-currently-playing user-read-playback-state"

_result = {}
_done = threading.Event()


def b64url(raw):
    """base64url without padding, which is what RFC 7636 asks for."""
    return base64.urlsafe_b64encode(raw).decode().rstrip("=")


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path != "/callback":
            self.send_response(404)
            self.end_headers()
            return

        params = urllib.parse.parse_qs(parsed.query)
        _result["code"] = params.get("code", [None])[0]
        _result["state"] = params.get("state", [None])[0]
        _result["error"] = params.get("error", [None])[0]

        ok = _result["code"] is not None
        body = (
            "<html><body style='font:16px system-ui;padding:3rem'>"
            + ("<h2>Done.</h2><p>Close this tab and go back to the terminal.</p>"
               if ok else
               f"<h2>Authorisation failed</h2><p>{_result['error']}</p>")
            + "</body></html>"
        ).encode()

        self.send_response(200 if ok else 400)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        _done.set()

    def log_message(self, *args):
        pass  # the default handler logs every request to stderr


def post_token(payload):
    # No Authorization header: with one, Spotify expects a client secret and
    # rejects the code_verifier.
    data = urllib.parse.urlencode(payload).encode()
    req = urllib.request.Request(
        "https://accounts.spotify.com/api/token",
        data=data,
        headers={"Content-Type": "application/x-www-form-urlencoded"},
    )
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            return json.load(r)
    except urllib.error.HTTPError as e:
        sys.exit(f"\nSpotify rejected the request ({e.code}):\n{e.read().decode()}")


def main():
    print(__doc__)
    print(f"Redirect URI to register in the dashboard:\n    {REDIRECT_URI}\n")

    client_id = input("Client ID: ").strip()
    if not client_id:
        sys.exit("The client ID is required.")

    # PKCE. The verifier stays in this process; only its hash goes to Spotify
    # until the code is redeemed, so an intercepted code is not usable.
    verifier = b64url(secrets.token_bytes(32))
    challenge = b64url(hashlib.sha256(verifier.encode("ascii")).digest())

    state = secrets.token_urlsafe(16)
    auth_url = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode({
        "client_id": client_id,
        "response_type": "code",
        "redirect_uri": REDIRECT_URI,
        "scope": SCOPES,
        "state": state,
        "code_challenge_method": "S256",
        "code_challenge": challenge,
        # Show the consent screen even if this app was approved before.
        "show_dialog": "true",
    })

    server = http.server.HTTPServer(("127.0.0.1", PORT), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    print("\nOpening your browser. Approve the request.")
    print(f"If nothing opens, paste this in yourself:\n\n{auth_url}\n")
    webbrowser.open(auth_url)

    if not _done.wait(timeout=300):
        sys.exit("Timed out waiting for the callback.")
    server.shutdown()

    if _result.get("error"):
        sys.exit(f"Authorisation denied: {_result['error']}")
    if _result.get("state") != state:
        sys.exit("State mismatch. Aborting rather than trusting this response.")

    tokens = post_token({
        "grant_type": "authorization_code",
        "code": _result["code"],
        "redirect_uri": REDIRECT_URI,
        "client_id": client_id,
        "code_verifier": verifier,
    })

    refresh = tokens.get("refresh_token")
    if not refresh:
        sys.exit(f"No refresh token came back:\n{json.dumps(tokens, indent=2)}")

    print("\n" + "=" * 68)
    print("Paste these two lines into include/config.h:\n")
    print(f'#define SPOTIFY_CLIENT_ID     "{client_id}"')
    print(f'#define SPOTIFY_REFRESH_TOKEN "{refresh}"')
    print("=" * 68)
    print("\nThere is no client secret line because the frame authenticates")
    print("with PKCE, so no secret is stored on it or compiled into it.")
    expiry = (datetime.date.today() + datetime.timedelta(days=180)).isoformat()
    print(f"\nThis token stops working on {expiry}.")
    print("Deploy relay/ and the frame will renew itself from a QR code before")
    print("then, and you will not have to run this again or reflash.")
    print("\nTreat the token like a password: it grants read access to your")
    print("listening activity until it lapses, or until you revoke it at")
    print("spotify.com/account/apps\n")


if __name__ == "__main__":
    main()
