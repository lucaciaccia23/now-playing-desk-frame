#include "artwork.h"
#include "placeholder.h"
#include "config.h"
#include <JPEGDEC.h>
#include <string.h>
#include <math.h>

uint16_t *artBuf = nullptr;
uint16_t *bgBuf  = nullptr;

// Scratch space for the JPEG at its native size, allocated per decode.
static uint16_t *decodeBuf = nullptr;
static int       decodeW = 0, decodeH = 0;

// Static, not a local: a JPEGDEC object is about 20KB and the loop task's
// stack is only 8KB.
static JPEGDEC dec;

// ---------------------------------------------------------------------------
// RGB565 helpers. These work on the 5/6/5-bit channels directly, without
// converting to 8 bits per channel, so the loops stay fast.

static inline void unpack(uint16_t p, int &r, int &g, int &b) {
  r = (p >> 11) & 0x1F;
  g = (p >> 5)  & 0x3F;
  b =  p        & 0x1F;
}

static inline uint16_t pack(int r, int g, int b) {
  return (uint16_t)((r << 11) | (g << 5) | b);
}

// Bilinear resize. Fine for modest ratios; past about 4x smaller it aliases.
static void resizeBilinear(const uint16_t *src, int sw, int sh,
                           uint16_t *dst, int dw, int dh) {
  const uint32_t xr = ((uint32_t)sw << 16) / dw;
  const uint32_t yr = ((uint32_t)sh << 16) / dh;

  for (int y = 0; y < dh; y++) {
    uint32_t sy = (uint32_t)y * yr;
    int y0 = sy >> 16;
    int fy = (sy >> 8) & 0xFF;
    int y1 = (y0 + 1 < sh) ? y0 + 1 : sh - 1;

    const uint16_t *row0 = src + (size_t)y0 * sw;
    const uint16_t *row1 = src + (size_t)y1 * sw;
    uint16_t *out = dst + (size_t)y * dw;

    for (int x = 0; x < dw; x++) {
      uint32_t sx = (uint32_t)x * xr;
      int x0 = sx >> 16;
      int fx = (sx >> 8) & 0xFF;
      int x1 = (x0 + 1 < sw) ? x0 + 1 : sw - 1;

      int r00, g00, b00, r01, g01, b01, r10, g10, b10, r11, g11, b11;
      unpack(row0[x0], r00, g00, b00);
      unpack(row0[x1], r01, g01, b01);
      unpack(row1[x0], r10, g10, b10);
      unpack(row1[x1], r11, g11, b11);

      int top_r = r00 + (((r01 - r00) * fx) >> 8);
      int top_g = g00 + (((g01 - g00) * fx) >> 8);
      int top_b = b00 + (((b01 - b00) * fx) >> 8);
      int bot_r = r10 + (((r11 - r10) * fx) >> 8);
      int bot_g = g10 + (((g11 - g10) * fx) >> 8);
      int bot_b = b10 + (((b11 - b10) * fx) >> 8);

      out[x] = pack(top_r + (((bot_r - top_r) * fy) >> 8),
                    top_g + (((bot_g - top_g) * fy) >> 8),
                    top_b + (((bot_b - top_b) * fy) >> 8));
    }
  }
}

// The ambient backdrop: the cover averaged to an AMB_GRID x AMB_GRID grid of
// colours, then blended across the screen. Saturation is boosted (averaging
// greys colours out), brightness is lowered (the cover stays brightest), and
// an ordered dither hides the banding of RGB565's few levels.

// Classic 4x4 Bayer matrix, scaled to the step between adjacent RGB565 levels.
static const uint8_t BAYER4[16] = {
   0,  8,  2, 10,
  12,  4, 14,  6,
   3, 11,  1,  9,
  15,  7, 13,  5
};

static void ambientBackdrop(const uint16_t *src, int sw, int sh, uint16_t *dst) {
  int gr[AMB_GRID * AMB_GRID], gg[AMB_GRID * AMB_GRID], gb[AMB_GRID * AMB_GRID];

  for (int cy = 0; cy < AMB_GRID; cy++) {
    int ys = (cy * sh) / AMB_GRID, ye = ((cy + 1) * sh) / AMB_GRID;
    if (ye <= ys) ye = ys + 1;

    for (int cx = 0; cx < AMB_GRID; cx++) {
      int xs = (cx * sw) / AMB_GRID, xe = ((cx + 1) * sw) / AMB_GRID;
      if (xe <= xs) xe = xs + 1;

      // Weighted by how colourful each pixel is, because a plain average of
      // opposite colours (pink and green) comes out brown.
      uint32_t ar = 0, ag = 0, ab = 0, wsum = 0;
      for (int sy = ys; sy < ye; sy++) {
        const uint16_t *row = src + (size_t)sy * sw;
        for (int sx = xs; sx < xe; sx++) {
          int r, g, b;
          unpack(row[sx], r, g, b);
          r = (r << 3) | (r >> 2);
          g = (g << 2) | (g >> 4);
          b = (b << 3) | (b >> 2);

          int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
          int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
          uint32_t w = 16 + (uint32_t)(hi - lo);   // 16 so greys still count

          ar += (uint32_t)r * w;
          ag += (uint32_t)g * w;
          ab += (uint32_t)b * w;
          wsum += w;
        }
      }
      int i = cy * AMB_GRID + cx;
      gr[i] = (int)(ar / wsum);
      gg[i] = (int)(ag / wsum);
      gb[i] = (int)(ab / wsum);
    }
  }

  for (int i = 0; i < AMB_GRID * AMB_GRID; i++) {
    int r = gr[i], g = gg[i], b = gb[i];

    // Push saturation away from the cell's own luma.
    int luma = (r * 77 + g * 150 + b * 29) >> 8;
    r = luma + (((r - luma) * AMB_SATURATION) >> 8);
    g = luma + (((g - luma) * AMB_SATURATION) >> 8);
    b = luma + (((b - luma) * AMB_SATURATION) >> 8);

    // Then bring the whole thing down so the cover stays dominant.
    r = (r * AMB_LEVEL) >> 8;
    g = (g * AMB_LEVEL) >> 8;
    b = (b * AMB_LEVEL) >> 8;

    gr[i] = r < 0 ? 0 : (r > 255 ? 255 : r);
    gg[i] = g < 0 ? 0 : (g > 255 ? 255 : g);
    gb[i] = b < 0 ? 0 : (b > 255 ? 255 : b);
  }

  // Bilinear across the grid, with the cell centres pinned to the panel's
  // edges so no band of flat colour appears around the border.
  const int last = AMB_GRID - 1;
  const uint32_t xr = ((uint32_t)last << 16) / (SCREEN_W - 1);
  const uint32_t yr = ((uint32_t)last << 16) / (SCREEN_H - 1);

  for (int y = 0; y < SCREEN_H; y++) {
    uint32_t sy = (uint32_t)y * yr;
    int y0 = sy >> 16;
    if (y0 > last - 1) y0 = last - 1;
    int fy = (sy - ((uint32_t)y0 << 16)) >> 8;      // 0-255
    const int row0 = y0 * AMB_GRID, row1 = (y0 + 1) * AMB_GRID;
    uint16_t *out = dst + (size_t)y * SCREEN_W;
    const uint8_t *bayerRow = BAYER4 + ((y & 3) << 2);

    for (int x = 0; x < SCREEN_W; x++) {
      uint32_t sx = (uint32_t)x * xr;
      int x0 = sx >> 16;
      if (x0 > last - 1) x0 = last - 1;
      int fx = (sx - ((uint32_t)x0 << 16)) >> 8;
      int x1 = x0 + 1;

      int tr = gr[row0 + x0] + (((gr[row0 + x1] - gr[row0 + x0]) * fx) >> 8);
      int tg = gg[row0 + x0] + (((gg[row0 + x1] - gg[row0 + x0]) * fx) >> 8);
      int tb = gb[row0 + x0] + (((gb[row0 + x1] - gb[row0 + x0]) * fx) >> 8);
      int br = gr[row1 + x0] + (((gr[row1 + x1] - gr[row1 + x0]) * fx) >> 8);
      int bg = gg[row1 + x0] + (((gg[row1 + x1] - gg[row1 + x0]) * fx) >> 8);
      int bb = gb[row1 + x0] + (((gb[row1 + x1] - gb[row1 + x0]) * fx) >> 8);

      int r = tr + (((br - tr) * fy) >> 8);
      int g = tg + (((bg - tg) * fy) >> 8);
      int b = tb + (((bb - tb) * fy) >> 8);

      // Ordered dither, scaled to one RGB565 step: 8 of 256 levels for red and
      // blue, 4 for green.
      int d = bayerRow[x & 3];
      r += (d >> 1);                  // 0-7, one 5-bit step
      g += (d >> 2);                  // 0-3, one 6-bit step
      b += (d >> 1);
      if (r > 255) r = 255;
      if (g > 255) g = 255;
      if (b > 255) b = 255;

      out[x] = pack(r >> 3, g >> 2, b >> 3);
    }
  }
}

// Rounds the cover's corners (Spotify's guidelines require it) by blending
// each corner pixel with the backdrop behind it. Antialiased, because a hard
// 4px corner looks chewed. Needs both buffers built.
static void roundArtCorners(uint16_t *art, const uint16_t *bg) {
  const int r = ART_RADIUS;
  if (r <= 0 || !art || !bg) return;

  for (int cy = 0; cy < r; cy++) {
    for (int cx = 0; cx < r; cx++) {
      // Distance from the corner circle's centre to this pixel's centre.
      float dx = (float)r - 0.5f - (float)cx;
      float dy = (float)r - 0.5f - (float)cy;
      float d = sqrtf(dx * dx + dy * dy);

      float cov = (float)r - d + 0.5f;        // 1 inside, 0 outside, ramp between
      if (cov >= 1.0f) continue;              // fully covered, leave the art alone
      int a = (cov <= 0.0f) ? 0 : (int)(cov * 256.0f + 0.5f);

      const int xs[4] = { cx, ART_SIZE - 1 - cx, cx, ART_SIZE - 1 - cx };
      const int ys[4] = { cy, cy, ART_SIZE - 1 - cy, ART_SIZE - 1 - cy };

      for (int k = 0; k < 4; k++) {
        int ax = xs[k], ay = ys[k];
        uint16_t *dst = art + (size_t)ay * ART_SIZE + ax;
        uint16_t back = bg[(size_t)(ART_Y + ay) * SCREEN_W + (ART_X + ax)];
        if (a == 0) { *dst = back; continue; }
        int fr, fg, fb, br, bg_, bb;
        unpack(*dst, fr, fg, fb);
        unpack(back, br, bg_, bb);
        *dst = pack((fr * a + br * (256 - a)) >> 8,
                    (fg * a + bg_ * (256 - a)) >> 8,
                    (fb * a + bb * (256 - a)) >> 8);
      }
    }
  }
}

static int jpegDraw(JPEGDRAW *block) {
  if (!decodeBuf) return 0;
  for (int y = 0; y < block->iHeight; y++) {
    int dy = block->y + y;
    if (dy < 0 || dy >= decodeH) continue;
    int copy = block->iWidth;
    if (block->x + copy > decodeW) copy = decodeW - block->x;
    if (copy <= 0) continue;
    memcpy(decodeBuf + (size_t)dy * decodeW + block->x,
           block->pPixels + (size_t)y * block->iWidth,
           (size_t)copy * sizeof(uint16_t));
  }
  return 1;
}

// ---------------------------------------------------------------------------
// The "cover is still downloading" card, built like a real cover so everything
// downstream treats it the same. The card itself is drawn in placeholder.cpp.

// Kept in PSRAM and built once at boot, because the ambient backdrop is the
// slow part of building a cover.
static uint16_t *phArt = nullptr;
static uint16_t *phBg  = nullptr;

static void buildPlaceholder() {
  phArt = (uint16_t *)ps_malloc((size_t)ART_SIZE * ART_SIZE * sizeof(uint16_t));
  phBg  = (uint16_t *)ps_malloc((size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t));
  if (!phArt || !phBg) {
    free(phArt); free(phBg);
    phArt = phBg = nullptr;
    Serial.println(F("[art] no PSRAM for the loading card; track changes "
                     "will keep the previous cover up until the new one lands"));
    return;
  }

  // Built in the real buffers, so the same functions work on it.
  placeholderCard(artBuf, ART_SIZE, C_PH_PANEL, C_PH_MARK);

  ambientBackdrop(artBuf, ART_SIZE, ART_SIZE, bgBuf);
  roundArtCorners(artBuf, bgBuf);

  memcpy(phArt, artBuf, (size_t)ART_SIZE * ART_SIZE * sizeof(uint16_t));
  memcpy(phBg,  bgBuf,  (size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t));
}

void artworkPlaceholder() {
  if (!phArt || !phBg || !artBuf || !bgBuf) return;
  memcpy(artBuf, phArt, (size_t)ART_SIZE * ART_SIZE * sizeof(uint16_t));
  memcpy(bgBuf,  phBg,  (size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t));
}

bool artworkInit() {
  bgBuf  = (uint16_t *)ps_malloc((size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t));
  artBuf = (uint16_t *)ps_malloc((size_t)ART_SIZE * ART_SIZE * sizeof(uint16_t));
  if (!artBuf || !bgBuf) {
    Serial.println(F("[art] PSRAM allocation failed. Is memory_type qio_opi?"));
    return false;
  }
  // Before artworkNeutral(), which then restores the boot state.
  buildPlaceholder();

  artworkNeutral();
  return true;
}

void artworkNeutral() {
  if (!bgBuf) return;
  // A cold near-black gradient rather than a flat field.
  for (int y = 0; y < SCREEN_H; y++) {
    int v = 2 + (6 * (SCREEN_H - y)) / SCREEN_H;
    uint16_t c = pack(v, v * 2, v + 2);
    uint16_t *row = bgBuf + (size_t)y * SCREEN_W;
    for (int x = 0; x < SCREEN_W; x++) row[x] = c;
  }
  if (artBuf) memset(artBuf, 0, (size_t)ART_SIZE * ART_SIZE * sizeof(uint16_t));
}

// Decodes a JPEG and builds the cover and backdrop into the given buffers, so
// a cover can be prepared in a cache slot while another is on screen. Uses
// shared scratch buffers, so calls must not overlap (all callers are on the
// main loop).
bool artworkBuildInto(const uint8_t *jpeg, size_t len,
                      uint16_t *outArt, uint16_t *outBg) {
  if (!outArt || !outBg) return false;

  if (!dec.openRAM((uint8_t *)jpeg, len, jpegDraw)) {
    Serial.println(F("[art] not a decodable JPEG"));
    return false;
  }

  decodeW = dec.getWidth();
  decodeH = dec.getHeight();
  if (decodeW <= 0 || decodeH <= 0 || decodeW > 1024 || decodeH > 1024) {
    dec.close();
    return false;
  }

  decodeBuf = (uint16_t *)ps_malloc((size_t)decodeW * decodeH * sizeof(uint16_t));
  if (!decodeBuf) { dec.close(); return false; }

  dec.setPixelType(RGB565_LITTLE_ENDIAN);
  int ok = dec.decode(0, 0, 0);
  dec.close();

  if (!ok) {
    free(decodeBuf);
    decodeBuf = nullptr;
    Serial.println(F("[art] decode failed"));
    return false;
  }

  resizeBilinear(decodeBuf, decodeW, decodeH, outArt, ART_SIZE, ART_SIZE);

  ambientBackdrop(decodeBuf, decodeW, decodeH, outBg);
  roundArtCorners(outArt, outBg);   // needs both buffers, so it goes last

  free(decodeBuf);
  decodeBuf = nullptr;
  return true;
}

bool artworkBuild(const uint8_t *jpeg, size_t len) {
  return artworkBuildInto(jpeg, len, artBuf, bgBuf);
}
