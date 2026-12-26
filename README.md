# Now Playing Desk Frame

<p align="center">
  <img src="assets/images/frame.jpg" width="420"
       alt="The frame on a desk, showing the album cover for Wonderwall by Oasis above the track title and artist">
</p>

A 4-inch square desk frame that shows whatever your Spotify account is playing:
the album art, with the track and artist underneath, on a background tinted
with the cover's own colours. A minute after the music stops or is paused, the
screen goes black and the backlight switches off.

> [!IMPORTANT]
> This needs **Spotify Premium**. Spotify requires the developer who owns the
> app to hold an active Premium subscription. See
> [the Premium requirement](docs/spotify.md#the-premium-requirement),
> or [No Premium?](#no-premium) for a free alternative.

---

## Tech stack

- **Firmware:** C++ on an ESP32-S3, Arduino framework, built with PlatformIO.
  Libraries: Arduino_GFX (display), JPEGDEC (album art), ArduinoJson and
  QRCode.
- **Display:** a 480x480 ST7701S IPS panel on a parallel RGB bus, drawn from a
  framebuffer in PSRAM.
- **Spotify:** the Web API with OAuth PKCE, so no client secret is stored on the
  device.
- **Sign-in relay:** a Cloudflare Worker (Python) with Workers KV.
- **Tools:** Python scripts for setup, the first sign-in, font generation
  (Pillow) and checking Spotify's TLS certificates.

---

## Parts

| Part | Notes |
|---|---|
| [Guition ESP32-S3-4848S040](https://www.aliexpress.com/item/1005008214679682.html) | 4" 480x480 IPS, ESP32-S3-WROOM-1 N16R8 (16MB flash, 8MB PSRAM), ST7701S panel, GT911 touch |

The board is on AliExpress
([this listing](https://www.aliexpress.com/item/1005008214679682.html)), or
search for `ESP32-4848S040` or `ESP32-S3-4848S040`. Buy the plain board, not a
wall-mount version with relays.

---

## Spotify setup

1. Go to the [developer dashboard](https://developer.spotify.com/dashboard) and
   create an app. Name and description do not matter.
2. Add this **exact** redirect URI:

   ```
   http://127.0.0.1:8888/callback
   ```

   It must be `127.0.0.1`, not `localhost`: Spotify's redirect URI rules ask
   for a loopback address in place of `localhost`.
3. Tick the **Web API** checkbox when asked which APIs you plan to use.
4. Under Settings, copy the Client ID. You do not need the Client secret: the
   frame authenticates with PKCE and no secret is ever stored on it.
5. Deploy the authorisation relay and add its redirect URI. It needs a free
   Cloudflare account and a few `wrangler` commands: see
   [relay/README.md](relay/README.md). The relay is what lets you renew the
   sign-in from your phone instead of a PC.
6. Add your keys. The easy way is `python tools/setup_config.py`, which asks
   for your Wi-Fi details, the Client ID and `SPOTIFY_RELAY_URL` and writes
   `include/config.h` for you. Or `copy include\config.h.example
   include\config.h` and fill those in by hand. Then flash.
7. The frame boots, finds no token, and shows a QR code. Scan it. Done.

If you would rather do the first authorisation from a PC, or you skipped the
relay, run `python tools/get_refresh_token.py` instead and paste the two
`#define` lines it prints into `include/config.h` before flashing.

### Renewing the sign-in twice a year

Spotify refresh tokens expire six months after you sign in, and refreshing
does not extend them. When that happens the frame shows a full-screen QR code:
scan it with your phone, approve the sign-in, and the frame reconnects with
nothing plugged in or reflashed. From fifteen days out it also shows the code
for twenty seconds a day, if you signed in through the QR code
(`REAUTH_WARN_DAYS 0` turns that off). The details, and why the relay is
needed, are in [docs/spotify.md](docs/spotify.md).

### Scopes

Read-only: `user-read-currently-playing` and `user-read-playback-state`. The
frame never asks for permission to control playback, because it never does.

---

## Build and flash

Install [PlatformIO](https://platformio.org/install/ide?install=vscode) (the
VS Code extension is easiest), then:

```
pio run -t upload
pio device monitor
```

The board uses a CH340 USB-to-serial bridge rather than the S3's native USB, so
`ARDUINO_USB_CDC_ON_BOOT` is set to 0 in `platformio.ini`. If you flip that to 1
you will get a working upload and a silent serial monitor.

If the upload does not take, hold BOOT, tap RESET, release BOOT, and retry.

**Built on real hardware:** this firmware was developed and tested on a working
frame built from exactly the board in [Parts](#parts). The pins are
corroborated by two independent sources, the init sequence and most timings come
from a working sketch for this board, and the pixel clock was chosen by testing
on the panel. If your panel misbehaves, work through
[Troubleshooting](docs/troubleshooting.md).

---

## Documentation

| Page | What's in it |
|---|---|
| [How it works](docs/how-it-works.md) | What each source file does, and how your Spotify sign-in is kept safe |
| [Design](docs/design.md) | Why the screen looks the way it does |
| [Spotify](docs/spotify.md) | The Premium requirement, and signing in again every six months |
| [Hardware](docs/hardware.md) | Board size, display settings, and why the ESP-IDF 5 move was reverted |
| [Troubleshooting](docs/troubleshooting.md) | Fixes for common problems |

---

## What I learned

- **Measure on the real hardware before keeping a fix.** I moved the firmware
  to ESP-IDF 5 to get a bounce buffer for the display. It built and ran, but
  on the panel a few pixels of occasional shear became a steady 25 pixel
  offset, and PSRAM throughput fell from 14 MB/s to 10. I reverted it and
  wrote down the numbers in [docs/hardware.md](docs/hardware.md).
- **Design around an API's limits instead of fighting them.** Spotify refresh
  tokens expire after six months no matter what, so the frame shows a QR code
  and a small Cloudflare relay lets me renew the sign-in from my phone.

---

## No Premium?

Use **Last.fm** as the data source instead. Connect Spotify to a Last.fm account
in your Spotify settings so it scrobbles, then poll
`user.getRecentTracks` with `&limit=1`, which flags the current track with
`nowplaying="true"` and includes album art URLs.

Trade-offs, honestly: the Last.fm API is free with no Premium requirement and no
OAuth dance (a plain API key in the query string), but scrobbles lag real
playback by a few seconds, there is no track position, and art comes from Last.fm's own cache, which is patchy for obscure records.

The Spotify-specific code is in `src/spotify.cpp` and the sign-in flow. The
panel, artwork pipeline and UI do not depend on where the track data comes
from.

---

## How it was built

I built this with [Claude Code](https://claude.com/claude-code) as a coding
partner. I chose the hardware, decided what the frame should do and how it
should look, and tested every change on the real panel, including measuring
the ESP-IDF 5 migration and reverting it when it made the picture worse. Claude Code
wrote most of the code and much of this README under my direction.

---

## License

The code is MIT licensed: see [LICENSE](LICENSE). Two files are the
exception: the Inter font in `assets/fonts/`, and `src/font_aa.cpp`, the glyph
data generated from it, keep Inter's
[SIL Open Font License](assets/fonts/Inter-OFL.txt).
