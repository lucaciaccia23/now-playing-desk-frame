#pragma once
#include <Arduino.h>

// Covers for the next queued tracks, decoded in advance so a track change
// does not wait for a download. Each slot holds a decoded cover and its
// backdrop. The least recently used slot is replaced, never the one on screen.

// Allocates the slots in PSRAM. False if there was no room; every other call
// then does nothing.
bool artCacheBegin();

bool artCacheHas(const char *url);

// Copies a cached cover into artBuf and bgBuf. False on a miss.
bool artCacheApply(const char *url);

// Decodes a JPEG into a slot. False if it will not decode or no slot is free.
bool artCacheStore(const char *url, const uint8_t *jpeg, size_t len);

// Caches whatever is in artBuf and bgBuf under this URL, which is cheaper
// than decoding the JPEG again.
bool artCacheAdopt(const char *url);

// Marks the cover on screen so it is never evicted. "" clears the mark.
void artCachePin(const char *url);
