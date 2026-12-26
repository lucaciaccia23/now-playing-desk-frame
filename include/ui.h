#pragma once
#include <Arduino.h>
#include "spotify.h"

// Starts the ST7701S panel and backlight. False if the panel did not start.
bool uiBegin();

void uiBacklight(uint8_t level);          // 0-255

// Full repaint. Pass startScrolling = false while the loading card is up; a
// later call with true starts long lines scrolling.
void uiNowPlaying(const NowPlaying &np, bool startScrolling = true);
void uiBlank();                           // black screen AND backlight off

// The panel shows a cover, a sign-in code, or nothing. Status messages go to
// the serial console, never the screen.

// Fills the screen with the sign-in QR code, as large as it fits.
bool uiReauthFullScreen(const char *url);

// Starts the marquee task and its mutex. Called by uiBegin().
void uiMarqueeBegin();

// Locks the panel framebuffer against the marquee task. Each drawing call
// locks for itself; use these only to group several calls.
void uiLock();
void uiUnlock();

// Stops any scrolling.
void uiMarqueeStop();

// Redraws only the album art, so a scrolling title is not interrupted. Used
// to swap the full-resolution cover in over the small one.
void uiArtworkOnly();

// Pauses the slide, then resumes it where it stopped. Can be nested. Used
// around the JPEG decode, which competes with the panel for the PSRAM bus.
void uiMarqueeHold();
void uiMarqueeRelease();
