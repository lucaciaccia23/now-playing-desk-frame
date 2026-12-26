# Hardware

## Dimensions

| | Value |
|---|---|
| Faceplate | 86 x 86 mm |
| Screen area | 71.8 x 70.2 mm |
| Depth | 14 mm |

## Display settings

The pins and timings in `include/panel.h` come from two sources that describe
this board, the
[ESPHome profile](https://devices.esphome.io/devices/guition-esp32-s3-4848s040/)
and [these Arduino sketches](https://github.com/davidegat/ESP32-4848S040-Fun),
then testing on the board:

| Pixel clock | Back porches | Refresh | Result |
|---|---|---|---|
| 12 MHz | 50/20 | 42.3 Hz | visible flicker |
| 18 MHz | 50/20 | 63.4 Hz | tore badly |
| 14 MHz | 20/10 | 53.2 Hz | faint shimmer |
| 16 MHz | 20/10 | 60.8 Hz | **used** |

The backlight runs at 25 kHz because at 1 kHz the board hums audibly.

## Why the ESP-IDF 5 migration was reverted

I moved the firmware to ESP-IDF 5 to use the display's bounce buffer. It ran,
but on the panel it made things worse, so I reverted it:

- PSRAM throughput fell from 14 MB/s to 10.
- Free internal memory fell from about 130 KB to 78 KB.
- A few pixels of occasional shear became a steady shift of about 25 pixels.
