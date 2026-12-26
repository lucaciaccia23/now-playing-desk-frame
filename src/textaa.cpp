#include "textaa.h"

// Decodes one UTF-8 character and advances the pointer. Bad input returns
// U+FFFD and skips one byte, so the rest of the line still decodes.
static uint32_t nextCp(const char **p) {
  const uint8_t *s = (const uint8_t *)*p;
  uint32_t c = *s++;

  int extra;
  if      (c < 0x80) { *p = (const char *)s; return c; }
  else if ((c & 0xE0) == 0xC0) { c &= 0x1F; extra = 1; }
  else if ((c & 0xF0) == 0xE0) { c &= 0x0F; extra = 2; }
  else if ((c & 0xF8) == 0xF0) { c &= 0x07; extra = 3; }
  else { *p = (const char *)s; return 0xFFFD; }

  for (int i = 0; i < extra; i++) {
    if ((*s & 0xC0) != 0x80) { *p = (const char *)s; return 0xFFFD; }
    c = (c << 6) | (*s++ & 0x3F);
  }
  *p = (const char *)s;
  return c;
}

// The glyph table is sorted by code point, so this is a binary search.
static const AaGlyph *find(const AaFont &f, uint32_t cp) {
  if (cp > 0xFFFF) return nullptr;
  int lo = 0, hi = (int)f.count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    const uint16_t c = f.glyphs[mid].cp;
    if      (c == cp) return &f.glyphs[mid];
    else if (c <  cp) lo = mid + 1;
    else              hi = mid - 1;
  }
  return nullptr;
}

// A missing character becomes '?' (or a space), so the gap does not look like
// a typo.
static const AaGlyph *findOrFallback(const AaFont &f, uint32_t cp) {
  const AaGlyph *g = find(f, cp);
  if (g) return g;
  g = find(f, '?');
  return g ? g : find(f, ' ');
}

int aaTextWidth(const AaFont &f, const char *utf8) {
  if (!utf8) return 0;
  uint32_t q4 = 0;                     // quarter pixels
  while (*utf8) {
    const AaGlyph *g = findOrFallback(f, nextCp(&utf8));
    if (g) q4 += g->advance;
  }
  return (int)((q4 + 2) >> 2);
}

void aaRowSpan(const AaFont &f, int baseline, int *y0, int *h) {
  if (y0) *y0 = baseline - f.ascent;
  if (h)  *h  = f.ascent + f.descent;
}

// Draws text at a fractional x, in sixteenths of a pixel, so a slow scroll
// moves a little every frame instead of jumping whole pixels. The atlas
// stores 4-bit coverage, so a fractional shift blends each column with its
// left neighbour: cov[c] * (1-f) + cov[c-1] * f. A shifted glyph is one
// column wider, so the loop runs one past g->w.
void aaDrawTextSub(uint16_t *fb, int fbW, int fbH,
                   const AaFont &f, const char *utf8,
                   int x16, int baseline, uint16_t colour) {
  if (!fb || !utf8) return;

  // Unpack once rather than per pixel.
  const uint32_t sr = (colour >> 11) & 0x1F;
  const uint32_t sg = (colour >>  5) & 0x3F;
  const uint32_t sb =  colour        & 0x1F;

  // Advances are in quarter pixels, so four sixteenths each.
  int32_t pen16 = x16;

  while (*utf8) {
    const AaGlyph *g = findOrFallback(f, nextCp(&utf8));
    if (!g) continue;

    const int32_t here16 = pen16;
    pen16 += (int32_t)g->advance * 4;
    if (!g->w || !g->h) continue;                 // space and friends

    // Floor, not truncate: a negative x is normal once the line slides left.
    const int32_t whole = (here16 >= 0) ? (here16 >> 4)
                                        : -((-here16 + 15) >> 4);
    const uint32_t frac = (uint32_t)(here16 - (whole << 4));    // 0..15

    const int gx = (int)whole + g->bx;
    const int gy = baseline - g->by;
    if (gx >= fbW || gx + g->w + 1 <= 0) continue;   // wholly off either side
    if (gy >= fbH || gy + g->h <= 0) continue;

    const uint32_t wCur  = 16u - frac;            // weight of column c
    const uint32_t wPrev = frac;                  // weight of column c-1
    const int stride  = (g->w + 1) / 2;           // rows are byte aligned
    const int lastCol = frac ? g->w : g->w - 1;

    for (int row = 0; row < g->h; row++) {
      const int py = gy + row;
      if (py < 0 || py >= fbH) continue;

      const uint8_t *src = f.bits + g->off + (size_t)row * stride;
      uint16_t *dst = fb + (size_t)py * fbW;

      for (int col = 0; col <= lastCol; col++) {
        // High nibble first, two pixels per byte. Zero past either end.
        const uint32_t aCur = (col < g->w)
            ? (uint32_t)((col & 1) ? (src[col >> 1] & 0x0F)
                                   : (src[col >> 1] >> 4))
            : 0u;
        const uint32_t aPrev = (col > 0)
            ? (uint32_t)(((col - 1) & 1) ? (src[(col - 1) >> 1] & 0x0F)
                                         : (src[(col - 1) >> 1] >> 4))
            : 0u;

        const uint32_t cov = aCur * wCur + aPrev * wPrev;     // 0..240
        if (!cov) continue;

        const int px = gx + col;
        if (px < 0 || px >= fbW) continue;

        if (cov == 240u) {                        // fully covered, no maths
          dst[px] = colour;
          continue;
        }

        // Coverage scaled to 0..255; 240 maps to exactly 255.
        const uint32_t af = (cov * 17u + 8u) >> 4;
        const uint32_t ai = 255u - af;

        const uint16_t d  = dst[px];
        const uint32_t dr = (d >> 11) & 0x1F;
        const uint32_t dg = (d >>  5) & 0x3F;
        const uint32_t db =  d        & 0x1F;

        const uint32_t r  = (dr * ai + sr * af + 128) >> 8;
        const uint32_t gg = (dg * ai + sg * af + 128) >> 8;
        const uint32_t b  = (db * ai + sb * af + 128) >> 8;

        dst[px] = (uint16_t)((r << 11) | (gg << 5) | b);
      }
    }
  }
}
