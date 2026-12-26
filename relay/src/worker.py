"""Cloudflare Worker: Spotify sign-in relay for the frame.

Spotify only redirects to HTTPS, so it sends the phone here after a sign-in.
This holds the code for two minutes, until the frame collects it. The code is
useless without the PKCE verifier, which never leaves the frame.
"""
import json
import re
from urllib.parse import parse_qs, urlsplit

from workers import Response, WorkerEntrypoint

# 128 bits of randomness, base64url, unpadded. Generated on the frame.
STATE_RE = re.compile(r"[A-Za-z0-9_-]{22}")

# Long enough for a slow sign-in. Workers KV's minimum TTL is 60 seconds.
TTL_SECONDS = 120

NO_STORE = {
    "Cache-Control": "no-store",
    "Referrer-Policy": "no-referrer",
}


def page(title, detail):
    # Self-contained (no external files), so it loads on a poor connection.
    html = (
        '<!doctype html><meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width,initial-scale=1">'
        f"<title>{title}</title>"
        "<style>html{color-scheme:light dark}body{margin:0;min-height:100vh;"
        "display:grid;place-items:center;font:16px/1.5 -apple-system,"
        'BlinkMacSystemFont,"Segoe UI",system-ui,sans-serif;text-align:center;'
        "padding:24px}h1{font-size:22px;font-weight:600;margin:0 0 8px}"
        "p{margin:0;opacity:.65}</style>"
        f"<div><h1>{title}</h1><p>{detail}</p></div>"
    )
    return Response(html, headers={
        "Content-Type": "text/html; charset=utf-8",
        "Content-Security-Policy": "default-src 'none'; style-src 'unsafe-inline'",
        **NO_STORE,
    })


def reply(body, status=200):
    return Response(json.dumps(body), status=status, headers={
        "Content-Type": "application/json",
        # Safe for any origin: a caller still needs the right 128-bit state.
        "Access-Control-Allow-Origin": "*",
        **NO_STORE,
    })


async def callback(params, env):
    """Spotify's redirect target. Register this exact URL in the app dashboard."""
    state = params.get("state", "")
    code = params.get("code", "")

    if not STATE_RE.fullmatch(state):
        return page("That link did not work", "Start again from the frame.")

    if params.get("error") or not code:
        return page("Not connected", "Spotify did not approve that. Try again from the frame.")

    await env.CODES.put("s:" + state, code, expirationTtl=TTL_SECONDS)
    return page("Connected", "Look at your frame. You can close this tab.")


async def claim(params, env):
    """The frame polls this. Each code can be read once, then it is deleted."""
    state = params.get("state", "")
    if not STATE_RE.fullmatch(state):
        return reply({"error": "bad_state"}, 400)

    key = "s:" + state
    code = await env.CODES.get(key)
    if not code:
        return reply({"error": "pending"}, 404)

    await env.CODES.delete(key)
    return reply({"code": code})


class Default(WorkerEntrypoint):
    async def fetch(self, request):
        url = urlsplit(request.url)
        params = {name: values[0] for name, values in parse_qs(url.query).items()}

        match request.method, url.path:
            case "GET", "/c":
                return await callback(params, self.env)
            case "GET", "/claim":
                return await claim(params, self.env)
            case _:
                return reply({"error": "not_found"}, 404)
