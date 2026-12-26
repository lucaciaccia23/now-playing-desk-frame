#pragma once
// Vertical sync, read from the panel's own VSYNC pin.
//
// The LCD reads the framebuffer from PSRAM continuously. Writing to rows the
// panel is reading at that moment shows as tearing, so writes are timed
// against the falling edge of VSYNC, which starts the blanking interval.

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// Attaches the interrupt. Call after gfx->begin(), once the panel is running.
void vsyncBegin();

// False if no edge has arrived for a few frames. Callers then just draw.
bool vsyncLive();

// Microseconds since the last falling edge. Check vsyncLive() first.
int32_t vsyncUsSince();

// Waits until the scanout is far enough above bandTop that a write taking
// needUs finishes before it arrives. False if no safe moment was found, and
// the caller should draw anyway.
bool vsyncAwaitSafe(int bandTop, uint32_t needUs);

// The task to wake on every VSYNC edge (the marquee), or nullptr.
void vsyncWakeTask(TaskHandle_t t);

// Waits until the scanout has just passed a band of rows, for writes too big
// to finish ahead of it. False if VSYNC is dead; write anyway.
bool vsyncAwaitBehind(int bandTop, int bandBot, uint32_t needUs);
