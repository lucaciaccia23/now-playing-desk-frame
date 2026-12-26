# Spotify: Premium and sign-in

## The Premium requirement

**This only works with Spotify Premium.** Spotify now requires the owner of a
developer app to have an active Premium subscription
([Spotify's announcement](https://developer.spotify.com/documentation/web-api/tutorials/february-2026-migration-guide)).
Creating the app is free and needs no approval.

Everything this project uses is still available to new apps, per Spotify's
[changelog](https://developer.spotify.com/documentation/web-api/references/changes/february-2026).

**On the free tier?** See [No Premium?](../README.md#no-premium).

## Signing in again every six months

Spotify's
[sign-in tokens expire](https://developer.spotify.com/blog/2026-06-18-refresh-token-expiration)
six months after you sign in, and nothing extends them. The frame makes
signing in again quick:

- **When the token expires**, the screen shows a QR code. Scan it with your
  phone, approve, and the frame is back. Nothing is plugged in or reflashed.
- **Fifteen days before**, the frame shows the same code briefly once a day as
  a reminder, if you signed in through its QR code. `REAUTH_WARN_DAYS 0` in
  `config.h` turns this off.

**Why the relay is needed.** Spotify will not send the sign-in back to a device
on your home network, so a small Cloudflare relay ([relay/](../relay/)) holds it
for two minutes until the frame collects it. The relay never sees your Spotify
token.

To test this without waiting six months, revoke access at
[spotify.com/account/apps](https://www.spotify.com/account/apps/).
