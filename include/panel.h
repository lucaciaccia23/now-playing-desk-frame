#pragma once
// Pin map and panel timings for the Guition ESP32-S3-4848S040, from its
// ESPHome device profile. The ST7701S panel needs both a 3-wire SPI init
// sequence and the 16-bit RGB bus; with only one, the screen lights up blank.

#define SCREEN_W 480
#define SCREEN_H 480

// Backlight PWM. 25 kHz is above hearing: at 1 kHz the board's inductor and
// ceramic capacitors audibly hum.
#define PIN_BACKLIGHT    38
#define BL_LEDC_CHANNEL   0
#define BL_LEDC_FREQ  25000
#define BL_LEDC_BITS      8

// 3-wire SPI, used once at boot to send the panel's init sequence. No MISO
// and no DC pin: the command/data bit is sent inside each 9-bit word.
#define PIN_LCD_CS      39
#define PIN_LCD_SCK     48
#define PIN_LCD_MOSI    47

// Parallel RGB bus control lines.
#define PIN_DE          18
#define PIN_HSYNC       16
#define PIN_VSYNC       17
#define PIN_PCLK        21

// RGB565 data lines, least-significant bit first.
#define PIN_R0 11
#define PIN_R1 12
#define PIN_R2 13
#define PIN_R3 14
#define PIN_R4  0
#define PIN_G0  8
#define PIN_G1 20
#define PIN_G2  3
#define PIN_G3 46
#define PIN_G4  9
#define PIN_G5 10
#define PIN_B0  4
#define PIN_B1  5
#define PIN_B2  6
#define PIN_B3  7
#define PIN_B4 15

// Panel timings. With these porches a frame is 518 x 508 pixel clocks, so
// 16 MHz gives 60.8 Hz. Faster clocks tore the image; slower ones flickered.
#define RGB_PCLK_HZ        16000000

// Bounce buffer size. It has no effect on this build, because Arduino core
// 2.x does not pass it to the driver. vsync.cpp times writes instead.
#define RGB_BOUNCE_PX      (SCREEN_W * 40)
#define RGB_HSYNC_POLARITY  1
#define RGB_HSYNC_FRONT    10
#define RGB_HSYNC_PULSE     8
#define RGB_HSYNC_BACK     20
#define RGB_VSYNC_POLARITY  1
#define RGB_VSYNC_FRONT    10
#define RGB_VSYNC_PULSE     8
#define RGB_VSYNC_BACK     10
#define RGB_PCLK_NEG        0

