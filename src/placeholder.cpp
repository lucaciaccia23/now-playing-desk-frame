#include "placeholder.h"
#include <math.h>

// The iOS lock screen's "no artwork" card. The constants are measurements
// from a screenshot divided by the card size. The mountain is a thick stroke,
// not a filled shape.
#define PH_GLYPH_W   0.4593f    // of the card
#define PH_GLYPH_H   0.3771f
#define PH_STROKE    0.0901f    // of the glyph width, frame and mountain alike

#define PH_CIRCLE_X  0.7515f    // of the glyph width
#define PH_CIRCLE_Y  0.3035f    // of the glyph height
#define PH_CIRCLE_D  0.1370f    // of the glyph width

#define PH_SS 8                 // sub-samples per axis, 64 per pixel

// The mountain line, as fractions of the glyph box. The end points run past
// the inner frame so the line meets it cleanly.
static const float PH_MX[] = { 0.040f, 0.3160f, 0.5220f, 0.6520f, 0.9600f };
static const float PH_MY[] = { 0.665f, 0.3260f, 0.5570f, 0.4800f, 0.6800f };
#define PH_MN 5

static inline float sdSegment(float px, float py,
                              float ax, float ay, float bx, float by) {
  const float vx = bx - ax, vy = by - ay;
  const float wx = px - ax, wy = py - ay;
  const float len2 = vx * vx + vy * vy;
  float t = len2 > 0.0f ? (wx * vx + wy * vy) / len2 : 0.0f;
  if (t < 0.0f) t = 0.0f;
  if (t > 1.0f) t = 1.0f;
  const float dx = wx - t * vx, dy = wy - t * vy;
  return sqrtf(dx * dx + dy * dy);
}

// Is this point inside the mark: the frame outline, the circle, or the
// mountain stroke, all clipped to the glyph box.
static bool inMark(float px, float py,
                   float gx0, float gy0, float gw, float gh,
                   float stroke) {
  const float lx = px - gx0, ly = py - gy0;
  if (lx < 0.0f || ly < 0.0f || lx > gw || ly > gh) return false;

  // Frame: a plain rectangle outline with square corners.
  const float in0 = stroke, in1x = gw - stroke, in1y = gh - stroke;
  if (lx < in0 || ly < in0 || lx > in1x || ly > in1y) return true;

  {
    const float cx = gw * PH_CIRCLE_X, cy = gh * PH_CIRCLE_Y;
    const float r  = gw * PH_CIRCLE_D * 0.5f;
    const float dx = lx - cx, dy = ly - cy;
    if (dx * dx + dy * dy <= r * r) return true;
  }

  // The mountain, as a stroked polyline with round joins.
  for (int i = 0; i + 1 < PH_MN; i++) {
    const float d = sdSegment(lx, ly,
                              gw * PH_MX[i],     gh * PH_MY[i],
                              gw * PH_MX[i + 1], gh * PH_MY[i + 1]);
    if (d <= stroke * 0.5f) return true;
  }
  return false;
}

void placeholderCard(uint16_t *dst, int size, uint16_t panel, uint16_t mark) {
  if (!dst || size <= 0) return;

  // Snapped to whole pixels so straight edges stay sharp. Antialiasing is spent
  // only on the circle and the diagonals, like the badge.
  int gw = (int)(size * PH_GLYPH_W + 0.5f);
  int gh = (int)(size * PH_GLYPH_H + 0.5f);
  int stroke = (int)(gw * PH_STROKE + 0.5f);
  if (stroke < 1) stroke = 1;
  const int gx0 = (size - gw) / 2;
  const int gy0 = (size - gh) / 2;

  const float step   = 1.0f / PH_SS;
  const int   total  = PH_SS * PH_SS;

  const int pr = (panel >> 11) & 0x1F, pg = (panel >> 5) & 0x3F, pb = panel & 0x1F;
  const int mr = (mark  >> 11) & 0x1F, mg = (mark  >> 5) & 0x3F, mb = mark  & 0x1F;

  for (int y = 0; y < size; y++) {
    uint16_t *row = dst + (size_t)y * size;
    for (int x = 0; x < size; x++) {
      // Outside the glyph box entirely, which is most of the card.
      if (x < gx0 || y < gy0 || x >= gx0 + gw || y >= gy0 + gh) {
        row[x] = panel;
        continue;
      }

      int hits = 0;
      for (int sy = 0; sy < PH_SS; sy++) {
        const float fy = (float)y + ((float)sy + 0.5f) * step;
        for (int sx = 0; sx < PH_SS; sx++) {
          const float fx = (float)x + ((float)sx + 0.5f) * step;
          if (inMark(fx, fy, (float)gx0, (float)gy0, (float)gw, (float)gh,
                     (float)stroke)) hits++;
        }
      }

      if (!hits)          { row[x] = panel; continue; }
      if (hits == total)  { row[x] = mark;  continue; }

      const int a = hits, ia = total - hits;
      row[x] = (uint16_t)
          (((((pr * ia + mr * a + total / 2) / total) & 0x1F) << 11) |
           ((((pg * ia + mg * a + total / 2) / total) & 0x3F) <<  5) |
            (((pb * ia + mb * a + total / 2) / total) & 0x1F));
    }
  }
}
