# Authorisation relay

A Cloudflare Worker, written in Python, that lets the frame re-authorise with
Spotify from a phone, with no PC and no reflash. See
[`src/worker.py`](src/worker.py) for what it does and, more importantly, what
it never sees.

You deploy this once. After that it sits idle for six months at a time.

## Deploy

You need a Cloudflare account; the free plan asks for no card. It allows 10 ms
of CPU time per request, so check the Worker's logs for limit errors after your
first sign-in. You also need [Node](https://nodejs.org) for `npx` and
[uv](https://docs.astral.sh/uv/) for `pywrangler`, Cloudflare's tool for Python
Workers.

```
cd relay
npx wrangler login
npx wrangler kv namespace create CODES
```

That last command prints an `id`. Paste it into `wrangler.toml`, replacing
`PASTE_THE_NAMESPACE_ID_HERE`, then:

```
uv run pywrangler deploy
```

It prints the hostname it published to, something like
`https://desk-frame-auth.YOUR-SUBDOMAIN.workers.dev`.

## Register the redirect URI

In the [Spotify developer dashboard](https://developer.spotify.com/dashboard),
open the app, click Settings, and add this to Redirect URIs, character for
character, with the `/c` on the end:

```
https://desk-frame-auth.YOUR-SUBDOMAIN.workers.dev/c
```

Leave the existing `http://127.0.0.1:8888/callback` in place. That one is what
`tools/get_refresh_token.py` uses, and it stays as the recovery path.

## Tell the frame

Put the base URL, with no trailing slash and no `/c`, in `include/config.h`:

```c
#define SPOTIFY_RELAY_URL "https://desk-frame-auth.YOUR-SUBDOMAIN.workers.dev"
```

## Check it works

Before flashing anything, prove the two routes with a made-up code. The state
has to be 22 base64url characters or it is rejected, which is the point.

```
BASE=https://desk-frame-auth.YOUR-SUBDOMAIN.workers.dev
S=AAAAAAAAAAAAAAAAAAAAAA

curl -s "$BASE/c?state=$S&code=pretend"     # a Connected page
curl -s "$BASE/claim?state=$S"              # {"code": "pretend"}
curl -s "$BASE/claim?state=$S"              # {"error": "pending"}, it is one-shot
curl -s "$BASE/claim?state=short"           # {"error": "bad_state"}
curl -si "$BASE/c?state=$S&code=x" | head -1  # 200, never a 3xx
```

## Cost and lifetime

Nothing, while it stays within the free plan's limits. A Worker with no traffic
costs nothing and is not reaped for inactivity, but the KV namespace and the
Worker both live in your Cloudflare account, so deleting the account or the
Worker means the frame can no longer re-authorise from the phone.
`tools/get_refresh_token.py` still works in that case.
