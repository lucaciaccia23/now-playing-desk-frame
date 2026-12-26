#pragma once
#include <Arduino.h>
#include "panel.h"
#include "layout.h"

// Both live in PSRAM for the life of the program: bgBuf is the full-screen
// backdrop, artBuf the cover drawn on top of it.
extern uint16_t *artBuf;   // ART_SIZE * ART_SIZE, RGB565
extern uint16_t *bgBuf;    // SCREEN_W * SCREEN_H, RGB565

// Allocates the buffers. False if PSRAM is missing (needs qio_opi memory).
bool artworkInit();

// Decodes a JPEG into artBuf and bgBuf. False if it will not decode, and the
// old contents are kept.
bool artworkBuild(const uint8_t *jpeg, size_t len);

// The same, into other buffers (a cache slot). Shares one decode buffer, so
// only one may run at a time.
bool artworkBuildInto(const uint8_t *jpeg, size_t len,
                      uint16_t *outArt, uint16_t *outBg);

// Dark gradient backdrop and blank art, for boot and for failed covers.
void artworkNeutral();

// Copies the "still downloading" card and its backdrop into the buffers. Both
// are built once at boot.
void artworkPlaceholder();

