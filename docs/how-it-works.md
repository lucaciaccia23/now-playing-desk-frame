# How it works

| File | Job |
|---|---|
| `src/main.cpp` | Start-up, Wi-Fi, what the screen shows when, and when to poll |
| `src/spotify.cpp` | Sign-in, polling Spotify, and downloading covers |
| `src/pkce.cpp` | Lets the frame sign in without storing a client secret |
| `src/artwork.cpp` | Decodes and resizes covers, and makes the backdrop |
| `src/artcache.cpp` | Keeps upcoming covers in memory, so a track change does not wait for a download |
| `src/ui.cpp` | All drawing: cover, title, artist, scrolling text, QR code |
| `src/textaa.cpp` | Draws smooth, antialiased text |
| `src/font_aa.cpp` | The fonts it draws with |
| `src/badge.cpp` | The explicit badge |
| `src/placeholder.cpp` | The card shown while a cover loads |
| `src/vsync.cpp` | Times scrolling repaints so the text does not tear |
| `include/layout.h` | Every position, size and colour on screen |
| `include/panel.h` | The display's pins and timings |
| `include/spotify_roots.h` | The certificates used to check Spotify's servers |

**Polling** is once a second while anything is on screen, and every 10 seconds
once the screen has gone dark.

**Sign-in tokens are saved to the board's flash**, because Spotify issues a new
one each time the old one is refreshed.

## Security

- **Connections are checked** against the certificates in
  `include/spotify_roots.h`, so nobody on your network can intercept the
  Spotify token. To check them before you flash, run
  `python tools/check_tls_roots.py`.
- **Access is read-only.** The frame can see what is playing but cannot control
  playback.
- **The Wi-Fi password and Spotify token are stored on the board unencrypted**,
  so treat physical access to the board as access to your Spotify listening
  data. You can revoke it any time at
  [spotify.com/account/apps](https://www.spotify.com/account/apps/).
