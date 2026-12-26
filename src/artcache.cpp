#include "artcache.h"
#include "artwork.h"
#include "config.h"

#include <esp_heap_caps.h>
#include <string.h>

#ifndef ARTCACHE_SLOTS
#define ARTCACHE_SLOTS 4
#endif

struct Slot {
  char      url[256];
  uint16_t *art;
  uint16_t *bg;
  uint32_t  used;      // monotonic counter, 0 when the slot is empty
};

static Slot    slots[ARTCACHE_SLOTS];
static uint32_t clockTick = 0;
static bool    ready = false;
static char    pinned[256] = {0};

static const size_t ART_BYTES = (size_t)ART_SIZE * ART_SIZE * sizeof(uint16_t);
static const size_t BG_BYTES  = (size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t);

bool artCacheBegin() {
  if (ready) return true;

  for (int i = 0; i < ARTCACHE_SLOTS; i++) {
    slots[i].art = (uint16_t *)ps_malloc(ART_BYTES);
    slots[i].bg  = (uint16_t *)ps_malloc(BG_BYTES);
    slots[i].url[0] = 0;
    slots[i].used = 0;

    if (!slots[i].art || !slots[i].bg) {
      // Keep the slots that fit. Two slots give most of the benefit of four.
      free(slots[i].art);
      free(slots[i].bg);
      slots[i].art = slots[i].bg = nullptr;
      Serial.printf("[cache] only %d of %d slots fitted in PSRAM\n",
                    i, ARTCACHE_SLOTS);
      break;
    }
  }

  int have = 0;
  for (int i = 0; i < ARTCACHE_SLOTS; i++) if (slots[i].art) have++;
  ready = have > 0;

  Serial.printf("[cache] %d slots, %u KB, %u KB PSRAM left\n", have,
                (unsigned)((have * (ART_BYTES + BG_BYTES)) / 1024),
                (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
  return ready;
}

static Slot *find(const char *url) {
  if (!ready || !url || !*url) return nullptr;
  for (int i = 0; i < ARTCACHE_SLOTS; i++) {
    if (slots[i].art && slots[i].used && strcmp(slots[i].url, url) == 0) {
      return &slots[i];
    }
  }
  return nullptr;
}

bool artCacheHas(const char *url) { return find(url) != nullptr; }

void artCachePin(const char *url) {
  if (url) strlcpy(pinned, url, sizeof(pinned));
  else     pinned[0] = 0;
}

bool artCacheApply(const char *url) {
  Slot *s = find(url);
  if (!s || !artBuf || !bgBuf) return false;

  s->used = ++clockTick;
  memcpy(artBuf, s->art, ART_BYTES);
  memcpy(bgBuf,  s->bg,  BG_BYTES);
  return true;
}

// A free slot, or the least recently used one that is not on screen.
static Slot *victim() {
  Slot *best = nullptr;
  for (int i = 0; i < ARTCACHE_SLOTS; i++) {
    Slot *s = &slots[i];
    if (!s->art) continue;
    if (!s->used) return s;                                   // never filled
    if (pinned[0] && strcmp(s->url, pinned) == 0) continue;   // on screen
    if (!best || s->used < best->used) best = s;
  }
  return best;
}

bool artCacheAdopt(const char *url) {
  if (!ready || !url || !*url || !artBuf || !bgBuf) return false;
  if (find(url)) return true;

  // The pin is still on the old track, so the cover on screen is safe.
  Slot *s = victim();
  if (!s) return false;

  memcpy(s->art, artBuf, ART_BYTES);
  memcpy(s->bg,  bgBuf,  BG_BYTES);
  strlcpy(s->url, url, sizeof(s->url));
  s->used = ++clockTick;
  return true;
}

bool artCacheStore(const char *url, const uint8_t *jpeg, size_t len) {
  if (!ready || !url || !*url || !jpeg || !len) return false;
  if (find(url)) return true;                                 // already have it

  Slot *s = victim();
  if (!s) return false;

  // Built straight into the slot, which is only claimed if the build succeeds.
  if (!artworkBuildInto(jpeg, len, s->art, s->bg)) {
    s->url[0] = 0;
    s->used = 0;
    return false;
  }

  strlcpy(s->url, url, sizeof(s->url));
  s->used = ++clockTick;
  return true;
}
