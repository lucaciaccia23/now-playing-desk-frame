#include <Arduino_GFX_Library.h>
#include <qrcode.h>

#include "qrfit.h"
#include "textaa.h"
#include "vsync.h"
#include "badge.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

#include "ui.h"
#include "panel.h"
#include "artwork.h"
#include "config.h"
#include <time.h>
#include <string.h>

#include "layout.h"

static Arduino_DataBus *bus = nullptr;
static Arduino_ESP32RGBPanel *panel = nullptr;
static Arduino_RGB_Display *gfx = nullptr;

bool uiBegin() {
  // 3-wire SPI, used once to send the ST7701S init sequence. The panel has no
  // DC pin, so DC is GFX_NOT_DEFINED.
  bus = new Arduino_SWSPI(GFX_NOT_DEFINED /* DC */, PIN_LCD_CS,
                          PIN_LCD_SCK, PIN_LCD_MOSI, GFX_NOT_DEFINED /* MISO */);

  panel = new Arduino_ESP32RGBPanel(
      PIN_DE, PIN_VSYNC, PIN_HSYNC, PIN_PCLK,
      PIN_R0, PIN_R1, PIN_R2, PIN_R3, PIN_R4,
      PIN_G0, PIN_G1, PIN_G2, PIN_G3, PIN_G4, PIN_G5,
      PIN_B0, PIN_B1, PIN_B2, PIN_B3, PIN_B4,
      RGB_HSYNC_POLARITY, RGB_HSYNC_FRONT, RGB_HSYNC_PULSE, RGB_HSYNC_BACK,
      RGB_VSYNC_POLARITY, RGB_VSYNC_FRONT, RGB_VSYNC_PULSE, RGB_VSYNC_BACK,
      // The trailing arguments are library defaults, written out only to reach
      // the last one, RGB_BOUNCE_PX (see panel.h).
      RGB_PCLK_NEG, RGB_PCLK_HZ, false /* useBigEndian */,
      0 /* de_idle_high */, 0 /* pclk_idle_high */, RGB_BOUNCE_PX);

  // st7701_type9_init_operations is the init sequence Arduino_GFX ships for
  // this panel. If the picture is scrambled or inverted, try another type.
  gfx = new Arduino_RGB_Display(
      SCREEN_W, SCREEN_H, panel, 0 /* rotation */, true /* auto_flush */,
      bus, GFX_NOT_DEFINED /* RST */,
      st7701_type9_init_operations, sizeof(st7701_type9_init_operations));

  if (!gfx->begin()) return false;

  // The panel now drives PIN_VSYNC, so the interrupt has edges to catch.
  vsyncBegin();

  gfx->fillScreen(0x0000);

  // After vsyncBegin(), because the task it starts is woken by that interrupt.
  uiMarqueeBegin();
  return true;
}

void uiBacklight(uint8_t level) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(PIN_BACKLIGHT, BL_LEDC_FREQ, BL_LEDC_BITS);
  ledcWrite(PIN_BACKLIGHT, level);
#else
  static bool attached = false;
  if (!attached) {
    ledcSetup(BL_LEDC_CHANNEL, BL_LEDC_FREQ, BL_LEDC_BITS);
    ledcAttachPin(PIN_BACKLIGHT, BL_LEDC_CHANNEL);
    attached = true;
  }
  ledcWrite(BL_LEDC_CHANNEL, level);
#endif
}

// ---------------------------------------------------------------------------
// Text helpers
//
// Each takes its target as an argument, because a scrolling line is drawn
// into an off-screen band, not onto the panel. Text is blended straight into
// the target's framebuffer and the cache is flushed once at the end.

static uint16_t *targetFb(Arduino_GFX *g, int *w, int *h) {
  if (g == static_cast<Arduino_GFX *>(gfx)) {
    *w = SCREEN_W;
    *h = SCREEN_H;
    return gfx->getFramebuffer();
  }
  // The only other target is a marquee band, which is an Arduino_Canvas.
  Arduino_Canvas *c = static_cast<Arduino_Canvas *>(g);
  *w = c->width();
  *h = c->height();
  return c->getFramebuffer();
}

// Writes the panel's cached rows back to PSRAM so the LCD sees them. Bands
// are flushed later by draw16bitRGBBitmap(), so they skip this.
static void targetFlush(Arduino_GFX *g, int y0, int h) {
  if (g != static_cast<Arduino_GFX *>(gfx)) return;
  if (y0 < 0) { h += y0; y0 = 0; }
  if (y0 + h > SCREEN_H) h = SCREEN_H - y0;
  if (h <= 0) return;
  Cache_WriteBack_Addr(
      (uint32_t)(gfx->getFramebuffer() + (size_t)y0 * SCREEN_W),
      (uint32_t)h * SCREEN_W * 2);
}

// Copies src into dst, cutting it with "..." until it fits maxW. Never splits
// a multi-byte UTF-8 character. Only used when a line cannot scroll.
static void fitText(const AaFont &f, const char *src, char *dst,
                    size_t dstSize, int maxW) {
  strlcpy(dst, src, dstSize);
  if (aaTextWidth(f, dst) <= maxW) return;

  size_t len = strlen(dst);
  while (len > 0) {
    do { len--; } while (len > 0 && ((uint8_t)dst[len] & 0xC0) == 0x80);
    if (len + 2 >= dstSize) continue;
    dst[len] = 0;
    char probe[192];
    snprintf(probe, sizeof(probe), "%s...", dst);
    if (aaTextWidth(f, probe) <= maxW) { strlcpy(dst, probe, dstSize); return; }
  }
}

// Gap between the title and the badge, scaled to the font (see EXP_GAP).
static int badgeGap(const AaFont &f) {
  return EXP_GAP_FOR(f.cap);
}

// Width of the text plus the badge, if any. Centring and scrolling both use
// this, so a title with a badge is treated as one unit.
static int groupWidth(const AaFont &f, const char *s, bool badge) {
  int w = aaTextWidth(f, s);
  if (badge) w += badgeGap(f) + EXP_SIZE;
  return w;
}

// Draws at x (in sixteenths of a pixel) rather than centred.
static void drawAtSub(Arduino_GFX *g, const AaFont &f, const char *s, int x16,
                      int baseline, uint16_t colour) {
  int fbW = 0, fbH = 0;
  uint16_t *fb = targetFb(g, &fbW, &fbH);
  if (!fb) return;

  aaDrawTextSub(fb, fbW, fbH, f, s, x16, baseline, colour);

  int y0 = 0, h = 0;
  aaRowSpan(f, baseline, &y0, &h);
  targetFlush(g, y0 - 1, h + 2);          // one row of margin either side
}

// Draws the explicit badge from badge.cpp onto the target.
static void drawExplicitBadge(Arduino_GFX *g, int x, int y) {
  int fbW = 0, fbH = 0;
  uint16_t *fb = targetFb(g, &fbW, &fbH);
  if (!fb) return;

  explicitBadge(fb, fbW, fbH, x, y, EXP_SIZE, C_EXP_BOX);
  targetFlush(g, y, EXP_SIZE);
}

// Draws the text and, if explicit, the badge after it, as one group starting
// at x16. The badge is snapped to whole pixels, which is invisible on a
// moving line.
static void drawGroupAtSub(Arduino_GFX *g, const AaFont &f, const char *s,
                           int x16, int baseline, int cap, uint16_t colour,
                           bool badge) {
  drawAtSub(g, f, s, x16, baseline, colour);

  if (badge) {
    // Arithmetic shift, so a negative x rounds down instead of toward zero.
    drawExplicitBadge(g, (x16 >> 4) + aaTextWidth(f, s) + badgeGap(f),
                      EXP_TOP(baseline, cap));
  }
}

static void drawGroupAt(Arduino_GFX *g, const AaFont &f, const char *s,
                        int x, int baseline, int cap, uint16_t colour,
                        bool badge) {
  drawGroupAtSub(g, f, s, x << 4, baseline, cap, colour, badge);
}

// One line centred on the panel, badge included.
static void drawBadgedLine(Arduino_GFX *g, const AaFont &f, const char *s,
                           int baseline, int cap, uint16_t colour,
                           bool badge) {
  const int x = (SCREEN_W - groupWidth(f, s, badge)) / 2;
  drawGroupAt(g, f, s, x, baseline, cap, colour, badge);
}

// ---------------------------------------------------------------------------
// Marquee
//
// A line too wide for its window slides left, pauses, slides back and pauses.
// Only that line's band is redrawn: composed off-screen, then copied to the
// panel. Three things keep the motion smooth:
//
// 1. It runs on its own task, so slow Spotify requests on the main loop do
//    not delay it.
// 2. Each copy waits for vertical sync, so it never lands on rows the panel
//    is reading (see vsync.cpp).
// 3. Text is placed at fractions of a pixel, so it moves a little every frame
//    instead of jumping a whole pixel at a time.

// Everything one line needs to redraw itself on every frame.
struct MarqLine {
  char     text[192];
  const AaFont *font;
  int      baseline;
  int      cap;
  int      winX, winW;    // the window the line is allowed to occupy
  int      travel;        // how far it has to slide, group width minus winW
  uint16_t colour;
  bool     badge;
  bool     active;        // false when the line fits and never moves
  int      lastOff16;     // last position painted, in sixteenths of a pixel

  // Each line has its own band, sized to its own window.
  Arduino_Canvas *band;
  uint16_t *bg;           // pristine backdrop for the band, or nullptr
};

static MarqLine marq[2];          // 0 title, 1 artist
static uint32_t marqT0 = 0;
static bool     marqRunning = false;

// Guards the panel framebuffer, which the main loop and the marquee task both
// write. Recursive because uiNowPlaying() locks and then calls functions that
// lock again.
static SemaphoreHandle_t uiMux = nullptr;

void uiLock()   { if (uiMux) xSemaphoreTakeRecursive(uiMux, portMAX_DELAY); }
void uiUnlock() { if (uiMux) xSemaphoreGiveRecursive(uiMux); }

// RAII lock: locks when created and unlocks when it goes out of scope, so an
// early return can never leave the lock held.
namespace {
struct UiLockGuard {
  UiLockGuard()  { uiLock(); }
  ~UiLockGuard() { uiUnlock(); }
};
}  // namespace
#define UI_LOCKED UiLockGuard uiLockGuard_

void uiMarqueeStop() { marqRunning = false; }

// Holds the slide still while the JPEG decode runs, the one job that visibly
// collides with scrolling on the PSRAM bus. The held time is credited back on
// release, so the line resumes where it stopped. Nestable.
static volatile int marqHold   = 0;
static uint32_t     marqHoldT0 = 0;

void uiMarqueeHold() {
  if (marqHold++ == 0) marqHoldT0 = millis();
}

void uiMarqueeRelease() {
  if (marqHold <= 0) { marqHold = 0; return; }
  if (--marqHold == 0) marqT0 += millis() - marqHoldT0;
}

// A band is redrawn from bgBuf, which does not include the cover, so the
// bands must sit clear of the cover. Checked at compile time.
static_assert(MARQ_BAND_TOP(TITLE_BASE, TITLE_CAP) >= ART_Y + ART_SIZE,
              "marquee band overlaps the album art, which is not in bgBuf");
static_assert(MARQ_BAND_TOP(ARTIST_BASE, ARTIST_CAP) >=
                  MARQ_BAND_TOP(TITLE_BASE, TITLE_CAP) + MARQ_BAND_H(TITLE_CAP),
              "the two marquee bands overlap each other");
static_assert(MARQ_BAND_TOP(ARTIST_BASE, ARTIST_CAP) +
                  MARQ_BAND_H(ARTIST_CAP) <= SCREEN_H,
              "marquee band runs off the bottom of the panel");

// Internal RAM to keep free when allocating marquee buffers, because a TLS
// handshake needs tens of KB of it. Past this, a band goes to PSRAM, which
// still works but costs more bus traffic.
#define MARQ_INTERNAL_RESERVE (92 * 1024)

// A canvas that puts its buffer in internal RAM when there is room, because
// PSRAM is slow while the panel is reading from it. Falls back to PSRAM.
class BandCanvas : public Arduino_Canvas {
 public:
  BandCanvas(int16_t w, int16_t h) : Arduino_Canvas(w, h, nullptr) {}
  bool allocate() {
    if (_framebuffer) return true;
    const size_t bytes = (size_t)_width * _height * 2;

    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > bytes + MARQ_INTERNAL_RESERVE) {
      _framebuffer = (uint16_t *)heap_caps_malloc(bytes,
                                                  MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (_framebuffer) {
      Serial.printf("[ui] band %dx%d in internal RAM\n", _width, _height);
    } else {
      _framebuffer = (uint16_t *)ps_malloc(bytes);
      if (_framebuffer) {
        Serial.printf("[ui] band %dx%d fell back to PSRAM\n", _width, _height);
      }
    }
    return _framebuffer != nullptr;
  }
};

// Allocates a line's band on first use and keeps it. False if that failed,
// and the line is cut with "..." instead. The backdrop copy is optional.
static bool marqEnsure(MarqLine &m) {
  const int h = MARQ_BAND_H(m.cap);

  if (!m.band) {
    BandCanvas *b = new BandCanvas((int16_t)m.winW, (int16_t)h);
    if (!b) return false;
    if (!b->allocate()) { delete b; return false; }
    m.band = b;
  }

  if (!m.bg) {
    const size_t bytes = (size_t)m.winW * h * 2;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > bytes + MARQ_INTERNAL_RESERVE) {
      m.bg = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      if (m.bg) Serial.printf("[ui] band backdrop cached, %u bytes\n", (unsigned)bytes);
    }
  }
  return true;
}

// Copies this line's slice of bgBuf. Must run after bgBuf is rebuilt for the
// new cover.
static void marqCacheBg(MarqLine &m) {
  if (!m.bg || !bgBuf) return;
  const int top = MARQ_BAND_TOP(m.baseline, m.cap);
  const int h   = MARQ_BAND_H(m.cap);
  for (int r = 0; r < h; r++) {
    memcpy(m.bg + (size_t)r * m.winW,
           bgBuf + (size_t)(top + r) * SCREEN_W + m.winX,
           (size_t)m.winW * 2);
  }
}

// Smoothstep easing, so the slide starts and stops gently instead of with a
// jerk. Returns 0..travel16 in sixteenths of a pixel.
static int marqEase16(uint32_t t, uint32_t span, int travel16) {
  if (span == 0) return travel16;
  float p = (float)t / (float)span;
  if (p > 1.0f) p = 1.0f;
  return (int)((float)travel16 * (p * p * (3.0f - 2.0f * p)) + 0.5f);
}

// Position as a function of elapsed time, so a dropped frame costs nothing:
// the next frame computes where the line should be by now.
static int marqOffset16(uint32_t elapsed, int travel) {
  const int travel16 = travel << 4;
  const uint32_t legMs = (uint32_t)travel * 1000u / MARQ_SPEED;
  const uint32_t cycle = 2u * MARQ_HOLD_MS + 2u * legMs;
  uint32_t t = elapsed % cycle;

  if (t < MARQ_HOLD_MS) return 0;                          // holding at the start
  t -= MARQ_HOLD_MS;
  if (t < legMs) return -marqEase16(t, legMs, travel16);    // sliding left
  t -= legMs;
  if (t < MARQ_HOLD_MS) return -travel16;                   // holding at the end
  t -= MARQ_HOLD_MS;
  return -(travel16 - marqEase16(t, legMs, travel16));      // sliding back
}

// Copying a band to the framebuffer in one burst can hold the PSRAM bus long
// enough to starve the LCD, which shifts the picture sideways for a frame. So
// the copy is done a few rows at a time, each flushed straight away.
#ifndef FB_CHUNK_ROWS
#define FB_CHUNK_ROWS 1
#endif
// Copies a band into the panel framebuffer FB_CHUNK_ROWS at a time. Replaces
// draw16bitRGBBitmap() for this path; no rotation or clipping is needed.
static void fbBlitPaced(const uint16_t *src, int x, int y, int w, int h) {
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) return;

  for (int r = 0; r < h; r += FB_CHUNK_ROWS) {
    const int rows = (h - r < FB_CHUNK_ROWS) ? (h - r) : FB_CHUNK_ROWS;
    for (int i = 0; i < rows; i++) {
      memcpy(fb + (size_t)(y + r + i) * SCREEN_W + x,
             src + (size_t)(r + i) * w, (size_t)w * 2);
    }
    // Flush from the chunk's first pixel to the last pixel of its bottom row.
    Cache_WriteBack_Addr((uint32_t)(fb + (size_t)(y + r) * SCREEN_W + x),
                         (uint32_t)(((rows - 1) * SCREEN_W + w) * 2));
  }
}

// Expected time of the framebuffer write, at about 16 MB/s, doubled for safety.
static uint32_t marqBlitCostUs(const MarqLine &m) {
  const size_t bytes = (size_t)m.winW * MARQ_BAND_H(m.cap) * 2;
  return (uint32_t)(bytes / 16) * 2;
}

// A step is composed first, then blitted. Composing only touches internal
// RAM, so it can happen any time. Only the blit, which writes PSRAM, waits
// for the beam.
//
// Composes one band. off16 is 0 at rest and negative as the line slides
// left, in sixteenths of a pixel. False if there is nothing to compose into.
static bool marqCompose(const MarqLine &m, int off16) {
  if (!m.band || !bgBuf) return false;
  uint16_t *fb = m.band->getFramebuffer();
  if (!fb) return false;

  const int top = MARQ_BAND_TOP(m.baseline, m.cap);
  const int h   = MARQ_BAND_H(m.cap);

  // Backdrop first, from the cached copy if there is one.
  if (m.bg) {
    memcpy(fb, m.bg, (size_t)m.winW * h * 2);
  } else {
    for (int r = 0; r < h; r++) {
      memcpy(fb + (size_t)r * m.winW,
             bgBuf + (size_t)(top + r) * SCREEN_W + m.winX,
             (size_t)m.winW * 2);
    }
  }

  // The band is the window, so anything past either end is clipped.
  drawGroupAtSub(m.band, *m.font, m.text, off16, m.cap + MARQ_PAD,
                 m.cap, m.colour, m.badge);
  return true;
}

// Copies a composed band to the panel. Call inside the window that
// vsyncAwaitSafe() grants.
static void marqBlit(const MarqLine &m) {
  if (!m.band) return;
  uint16_t *fb = m.band->getFramebuffer();
  if (!fb) return;

  const int top = MARQ_BAND_TOP(m.baseline, m.cap);
  fbBlitPaced(fb, m.winX, top, m.winW, MARQ_BAND_H(m.cap));
}

// One frame's worth of movement for both lines.
static void marqFrame() {
  if (!marqRunning) return;

  // A hold that is never released is dropped after MARQ_HOLD_CAP_MS.
  if (marqHold) {
    if (millis() - marqHoldT0 < MARQ_HOLD_CAP_MS) return;
    Serial.println(F("[ui] marquee hold expired; releasing it"));
    marqHold = 0;
    marqT0 += millis() - marqHoldT0;
  }

  const uint32_t elapsed = millis() - marqT0;

  for (int i = 0; i < 2; i++) {
    MarqLine &m = marq[i];
    if (!m.active || !m.band) continue;

    const int off16 = marqOffset16(elapsed, m.travel);
    // Skip lines that have not moved since the last frame.
    if (off16 == m.lastOff16) continue;

    const int top = MARQ_BAND_TOP(m.baseline, m.cap);

    // Compose outside the beam window; it only touches internal RAM.
    uiLock();
    const bool composed = (marqRunning && m.active) && marqCompose(m, off16);
    uiUnlock();
    if (!composed) continue;

    // Only the framebuffer write waits for the beam.
    vsyncAwaitSafe(top, marqBlitCostUs(m));

    uiLock();
    // Re-checked under the lock: the track may have changed since composing.
    if (marqRunning && m.active) {
      m.lastOff16 = off16;
      marqBlit(m);
    }
    uiUnlock();
  }
}

static TaskHandle_t marqTaskH = nullptr;

// Priority 2 (above the main loop's 1) so a VSYNC wake-up interrupts the loop.
// Pinned to core 1, because core 0 runs Wi-Fi at higher priorities.
#define MARQ_TASK_PRIO  2
#define MARQ_TASK_STACK 4096

static void marqTaskFn(void *) {
  for (;;) {
    // Wakes on every VSYNC. The 20 ms timeout keeps it going if VSYNC stops.
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));
    marqFrame();
  }
}

void uiMarqueeBegin() {
  if (!uiMux) uiMux = xSemaphoreCreateRecursiveMutex();
  if (marqTaskH) return;
  if (xTaskCreatePinnedToCore(marqTaskFn, "marquee", MARQ_TASK_STACK, nullptr,
                              MARQ_TASK_PRIO, &marqTaskH, 1) != pdPASS) {
    marqTaskH = nullptr;
    Serial.println(F("[ui] marquee task would not start; text will not scroll"));
    return;
  }
  vsyncWakeTask(marqTaskH);
  Serial.println(F("[ui] marquee task running, woken by vsync"));
}

// Lays out one line: centred if it fits, scrolling if not, and cut with "..."
// if it cannot scroll. squeezeW is the wider width a line may use to avoid
// scrolling (see SQUEEZE_W).
static void layoutLine(const NowPlaying &np, MarqLine &m, const char *src,
                       const AaFont &font, int baseline, int cap,
                       uint16_t colour, bool badge, int maxW, int squeezeW) {
  (void)np;
  m.font = &font;
  m.baseline = baseline;
  m.cap = cap;
  m.colour = colour;
  m.badge = badge;
  m.winX = (SCREEN_W - maxW) / 2;
  m.winW = maxW;
  m.travel = 0;
  m.lastOff16 = 0;
  m.active = false;

  strlcpy(m.text, src, sizeof(m.text));
  const int w = groupWidth(font, m.text, badge);

  // Fits, allowing for the squeeze: draw it centred on the panel.
  if (w <= squeezeW) {
    drawBadgedLine(gfx, font, m.text, baseline, cap, colour, badge);
    return;
  }

  if (marqEnsure(m)) {
    m.travel = w - maxW;
    m.active = true;

    // The backdrop just changed with the cover; copy it before the first step.
    marqCacheBg(m);
    // Draw frame zero now. No need to wait for VSYNC: this is inside a full
    // repaint already.
    if (marqCompose(m, 0)) marqBlit(m);
    return;
  }

  // No band buffer, so cut with "..." to fit maxW, less the badge.
  int textW = maxW;
  if (badge) textW -= EXP_SIZE + badgeGap(font);
  fitText(font, src, m.text, sizeof(m.text), textW);
  drawBadgedLine(gfx, font, m.text, baseline, cap, colour, badge);
}

// Full-screen repaint without tearing: written in bands, each just after the
// beam has left it (see vsyncAwaitBehind()). Without VSYNC, one plain copy.
#define REPAINT_BAND_ROWS 30

static void fullRepaintChased(const uint16_t *src) {
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb || !src) return;

  if (!vsyncLive()) {
    gfx->draw16bitRGBBitmap(0, 0, (uint16_t *)src, SCREEN_W, SCREEN_H);
    return;
  }

  // About 14 MB/s with the panel running, so ~2 ms a band; doubled for safety.
  const uint32_t bandBytes = (uint32_t)SCREEN_W * REPAINT_BAND_ROWS * 2;
  const uint32_t needUs    = (bandBytes / 14) * 2;

  for (int top = 0; top < SCREEN_H; top += REPAINT_BAND_ROWS) {
    int rows = SCREEN_H - top;
    if (rows > REPAINT_BAND_ROWS) rows = REPAINT_BAND_ROWS;

    // If the wait times out, write anyway.
    vsyncAwaitBehind(top, top + rows - 1, needUs);

    memcpy(fb + (size_t)top * SCREEN_W,
           src + (size_t)top * SCREEN_W,
           (size_t)rows * SCREEN_W * 2);
    Cache_WriteBack_Addr((uint32_t)(fb + (size_t)top * SCREEN_W),
                         (uint32_t)rows * SCREEN_W * 2);

  }
}

// Redraws only the cover, so a scrolling title is not restarted. Used to swap
// in the full-resolution cover. Written in bands behind the beam, like
// fullRepaintChased().
void uiArtworkOnly() {
  UI_LOCKED;

  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) {
    gfx->draw16bitRGBBitmap(ART_X, ART_Y, artBuf, ART_SIZE, ART_SIZE);
    return;
  }

  const uint32_t bandBytes = (uint32_t)ART_SIZE * REPAINT_BAND_ROWS * 2;
  const uint32_t needUs    = (bandBytes / 14) * 2;

  for (int r = 0; r < ART_SIZE; r += REPAINT_BAND_ROWS) {
    int rows = ART_SIZE - r;
    if (rows > REPAINT_BAND_ROWS) rows = REPAINT_BAND_ROWS;
    const int top = ART_Y + r;

    vsyncAwaitBehind(top, top + rows - 1, needUs);

    for (int i = 0; i < rows; i++) {
      memcpy(fb + (size_t)(top + i) * SCREEN_W + ART_X,
             artBuf + (size_t)(r + i) * ART_SIZE,
             (size_t)ART_SIZE * 2);
    }
    Cache_WriteBack_Addr((uint32_t)(fb + (size_t)top * SCREEN_W + ART_X),
                         (uint32_t)(((rows - 1) * SCREEN_W + ART_SIZE) * 2));

  }
}

void uiNowPlaying(const NowPlaying &np, bool startScrolling) {
  UI_LOCKED;
  fullRepaintChased(bgBuf);
  gfx->draw16bitRGBBitmap(ART_X, ART_Y, artBuf, ART_SIZE, ART_SIZE);

  uiMarqueeStop();

  const char *titleSrc  = np.title;
  const char *artistSrc = np.artist;

  layoutLine(np, marq[0], titleSrc, FONT_AA_TITLE, TITLE_BASE, TITLE_CAP,
             C_TITLE, np.explicitTrack, TITLE_MAX_W, TITLE_SQUEEZE_W);
  layoutLine(np, marq[1], artistSrc, FONT_AA_ARTIST, ARTIST_BASE, ARTIST_CAP,
             C_DIM, false, ARTIST_MAX_W, ARTIST_SQUEEZE_W);

  // The scroll clock starts now, so every title gets its full pause before it
  // moves. Nothing moves while the loading card is up (startScrolling false).
  marqRunning = startScrolling && (marq[0].active || marq[1].active);
  marqT0 = millis();

}

void uiBlank() {
  UI_LOCKED;
  uiMarqueeStop();
  // Backlight off too: an IPS panel showing black still glows in a dark room.
  gfx->fillScreen(0x0000);
  uiBacklight(0);
}

// `box` is the square the code plus its quiet zone must fit inside.
static bool drawQrScreen(const char *url, int box) {
  if (!url || !*url) return false;
  UI_LOCKED;
  uiMarqueeStop();

  // Sized for the largest version, then reused for whichever fits. Allocated
  // only while the QR code is drawn, which is rare.
  uint8_t *cells = (uint8_t *)malloc(qrcode_getBufferSize(QR_MAX_VERSION));
  if (!cells) return false;

  // Smallest version that holds the URL, for the biggest modules, which a phone
  // camera reads best. ECC_LOW, because a screen does not get smudged like
  // paper. See qrfit.h for why the version is chosen up front.
  const int version = qrVersionFor(strlen(url));
  QRCode qr;
  if (version == 0 || qrcode_initText(&qr, cells, (uint8_t)version,
                                      ECC_LOW, url) != 0) {
    free(cells);
    Serial.printf("[ui] %u byte URL does not fit a QR code we will draw\n",
                  (unsigned)strlen(url));
    return false;
  }

  // Whole pixels per module: fractional scaling makes uneven modules that
  // decoders misread. The leftover becomes extra white margin.
  const int span  = qr.size + 2 * QR_QUIET;
  const int scale = box / span;
  if (scale < QR_MIN_SCALE) {
    free(cells);
    Serial.printf("[ui] QR version %d would need %d px modules, too small\n",
                  qr.version, scale);
    return false;
  }

  const int plate = span * scale;
  const int top   = (SCREEN_H - plate) / 2;
  const int left  = (SCREEN_W - plate) / 2;

  // White to every edge, including the leftover margin.
  gfx->fillScreen(C_WHITE);

  const int originX = left + QR_QUIET * scale;
  const int originY = top  + QR_QUIET * scale;
  for (uint8_t y = 0; y < qr.size; y++) {
    for (uint8_t x = 0; x < qr.size; x++) {
      if (!qrcode_getModule(&qr, x, y)) continue;   // the ground is already white
      gfx->fillRect(originX + x * scale, originY + y * scale,
                    scale, scale, 0x0000);
    }
  }
  free(cells);

  Serial.printf("[ui] QR version %d, %d modules at %d px, %d px of code\n",
                qr.version, qr.size, scale, qr.size * scale);
  return true;
}

bool uiReauthFullScreen(const char *url) {
  // The whole screen is the box, limited by its shorter side.
  const int box = (SCREEN_W < SCREEN_H) ? SCREEN_W : SCREEN_H;
  return drawQrScreen(url, box);
}
