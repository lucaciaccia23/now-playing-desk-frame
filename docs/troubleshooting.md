# Troubleshooting

## The screen lights up but stays blank

The panel needs a start-up sequence that matches its revision, and this one
uses `st7701_type9_init_operations`.

1. Open `src/ui.cpp` and find `st7701_type9_init_operations`. It appears twice
   in the `Arduino_RGB_Display` call: once on its own and once inside
   `sizeof(...)`.
2. Change both to `st7701_type1_init_operations` and flash again.
3. If it is still blank, try type2, type3 and so on up to type9.

If the serial log (`pio device monitor`) says `display init failed`, the
display driver could not get the memory it needs. Follow "No PSRAM" below.

## It will not compile: `esp32-hal-periman.h: No such file or directory`

A newer Arduino_GFX was installed. Versions from 1.6.8 need a newer ESP32 core
than this project uses.

1. Check that `platformio.ini` still says
   `moononournation/GFX Library for Arduino@1.6.0`, with no `^` or `~` in
   front of the version.
2. Delete the `.pio` folder in the project, so the newer copy is removed.
3. Build again. PlatformIO downloads 1.6.0.

## The image tears or shears sideways

The display is being driven faster than your board can keep up with.

1. Open `include/panel.h` and change `RGB_PCLK_HZ` from `16000000` to
   `14000000`.
2. Flash again. The refresh rate drops from 60.8 Hz to 53.2 Hz, which can show
   a faint shimmer but should stop the tearing.

## "No PSRAM" on boot

The board's 8MB of memory was not switched on, so there is nowhere to put the
album art.

1. Check that `platformio.ini` has
   `board_build.arduino.memory_type = qio_opi`.
2. If it does, delete the `.pio` folder and build again from scratch.
3. If it still fails, make sure your board is the 16MB flash, 8MB PSRAM
   version (N16R8) listed in the README.

## Some characters show as question marks

The font covers English and most European languages. Anything else, such as
Greek, Cyrillic, Japanese or Korean, draws as `?`.

1. Open `tools/make_font.py` and add the character range you need to `RANGES`.
   Greek is `(0x0370, 0x03FF)` and Cyrillic is `(0x0400, 0x04FF)`; Inter
   already includes both.
2. Run `python tools/make_font.py`. It rewrites `src/font_aa.cpp`.
3. Flash again.

For Japanese, Korean or Chinese, you need a font that covers them, because
Inter does not. Each added range also makes the firmware larger.

## 403 from Spotify on every poll

Spotify is refusing the app, almost always because of the
[Premium requirement](spotify.md#the-premium-requirement).

1. Check that the account that **owns the app** in the developer dashboard has
   an active Premium subscription. The account you signed in with on the
   frame is not enough on its own.
2. In the dashboard, open the app's settings, then **Users Management**, and
   check that your Spotify account's email is listed. Spotify answers 403 to
   accounts that are not on that list.
3. If both are right and it still fails, revoke the frame at
   [spotify.com/account/apps](https://www.spotify.com/account/apps/) and sign
   in again.
