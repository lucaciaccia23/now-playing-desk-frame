#include "badge.h"
#include <math.h>
#include <string.h>

// Proportions as percentages of the badge size, taken from an iOS lock screen.
#define BADGE_RADIUS_PCT  21     // of the badge
#define BADGE_E_W_PCT     37
#define BADGE_E_H_PCT     53
#define BADGE_SPINE_PCT   11
#define BADGE_ARM_PCT     11

#define BADGE_SS 8               // sub-samples per axis, 64 per pixel

// Only the rounded corners are antialiased. The E is snapped to whole pixels,
// because antialiasing a straight edge only blurs it.
static inline bool inRoundBox(float px, float py, float cx, float cy,
                              float hw, float hh, float r) {
  const float qx = fabsf(px - cx) - hw + r;
  const float qy = fabsf(py - cy) - hh + r;
  const float ax = qx > 0.0f ? qx : 0.0f;
  const float ay = qy > 0.0f ? qy : 0.0f;
  const float m  = qx > qy ? qx : qy;
  return sqrtf(ax * ax + ay * ay) + (m < 0.0f ? m : 0.0f) - r <= 0.0f;
}

static inline bool inRectI(int px, int py, int x, int y, int w, int h) {
  return px >= x && px < x + w && py >= y && py < y + h;
}

// Coverage map, computed once per size and reused, because supersampling on
// every draw was slow enough to make the scroll stutter. Each entry counts the
// samples hit in one pixel (0 to 64); 0 means leave the backdrop as it is.
// 32 x 32 is enough for the 19px badge.
#define BADGE_CACHE_MAX 32
static uint8_t s_cov[BADGE_CACHE_MAX * BADGE_CACHE_MAX];
static int     s_covSize = 0;

// The badge's shape, relative to its top-left corner.
struct BadgeGeom {
  float s, r, cx, cy;
  int ex, ey, ew, eh, sp, arm, midY;
};

static BadgeGeom geomFor(int size) {
  BadgeGeom g;
  g.s  = (float)size;
  g.r  = g.s * BADGE_RADIUS_PCT / 100.0f;
  g.cx = g.s * 0.5f;
  g.cy = g.s * 0.5f;

  // The E on whole pixels. The arm is rounded first and the rest derived from
  // it, so the middle bar stays centred.
  g.arm = (size * BADGE_ARM_PCT + 50) / 100;  if (g.arm < 1) g.arm = 1;
  g.ew  = (size * BADGE_E_W_PCT  + 50) / 100; if (g.ew  < 3) g.ew  = 3;
  g.eh  = (size * BADGE_E_H_PCT  + 50) / 100; if (g.eh < 3 * g.arm) g.eh = 3 * g.arm;
  g.sp  = (size * BADGE_SPINE_PCT + 50) / 100; if (g.sp < 1) g.sp = 1;
  g.ex   = (size - g.ew) / 2;
  g.ey   = (size - g.eh) / 2;
  g.midY = g.ey + (g.eh - g.arm) / 2;
  return g;
}

// Samples hit for one pixel, 0 to BADGE_SS squared.
static int coverageAt(const BadgeGeom &g, int px, int py) {
  // The E is cut out of the box, so the backdrop shows through.
  if (inRectI(px, py, g.ex, g.ey, g.sp, g.eh)                    // spine
   || inRectI(px, py, g.ex, g.ey, g.ew, g.arm)                   // top arm
   || inRectI(px, py, g.ex, g.ey + g.eh - g.arm, g.ew, g.arm)    // bottom arm
   || inRectI(px, py, g.ex, g.midY, g.ew, g.arm)) {              // middle arm
    return 0;
  }

  const float step = 1.0f / BADGE_SS;
  int hits = 0;
  for (int sy = 0; sy < BADGE_SS; sy++) {
    const float fy = (float)py + ((float)sy + 0.5f) * step;
    for (int sx = 0; sx < BADGE_SS; sx++) {
      const float fx = (float)px + ((float)sx + 0.5f) * step;
      if (inRoundBox(fx, fy, g.cx, g.cy, g.s * 0.5f, g.s * 0.5f, g.r)) hits++;
    }
  }
  return hits;
}

static void buildCoverage(int size) {
  const BadgeGeom g = geomFor(size);
  for (int py = 0; py < size; py++)
    for (int px = 0; px < size; px++)
      s_cov[(size_t)py * size + px] = (uint8_t)coverageAt(g, px, py);
  s_covSize = size;
}

void explicitBadge(uint16_t *fb, int fbW, int fbH,
                   int x, int y, int size, uint16_t colour) {
  if (!fb || size <= 0) return;

  // A badge bigger than the cache is computed per pixel: slower, same shape.
  const bool cached = (size <= BADGE_CACHE_MAX);
  if (cached && size != s_covSize) buildCoverage(size);
  const BadgeGeom g = cached ? BadgeGeom() : geomFor(size);

  const int total = BADGE_SS * BADGE_SS;
  const int cr = (colour >> 11) & 0x1F;
  const int cg = (colour >>  5) & 0x3F;
  const int cb =  colour        & 0x1F;

  for (int ry = 0; ry < size; ry++) {
    const int py = y + ry;
    if (py < 0 || py >= fbH) continue;

    const uint8_t *cov = cached ? &s_cov[(size_t)ry * size] : nullptr;
    uint16_t      *row = fb + (size_t)py * fbW;

    for (int rx = 0; rx < size; rx++) {
      const int px = x + rx;
      if (px < 0 || px >= fbW) continue;

      const int a = cached ? cov[rx] : coverageAt(g, rx, ry);
      if (!a) continue;                      // outside the box, or the E

      uint16_t *dst = &row[px];
      if (a == total) { *dst = colour; continue; }

      const int ia = total - a;
      const int dr = (*dst >> 11) & 0x1F;
      const int dg = (*dst >>  5) & 0x3F;
      const int db =  *dst        & 0x1F;
      *dst = (uint16_t)
          (((((dr * ia + cr * a + total / 2) / total) & 0x1F) << 11) |
           ((((dg * ia + cg * a + total / 2) / total) & 0x3F) <<  5) |
            (((db * ia + cb * a + total / 2) / total) & 0x1F));
    }
  }
}
