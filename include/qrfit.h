#pragma once
#include <stddef.h>
#include <stdint.h>

#include "layout.h"

// Smallest QR version (at ECC_LOW) that holds `len` bytes, or 0 if none fits.
// Needed because ricmoo/QRCode does not check capacity: a payload that is too
// long still "succeeds" and gives an unreadable code. Capacities are from the
// QR spec (ISO/IEC 18004, table 7).
static inline int qrVersionFor(size_t len) {
  static const struct { uint8_t version; uint16_t capacity; } FITS[] = {
    { 10, 271 }, { 11, 321 }, { 12, 367 }, { 13, 425 }, { 14, 458 },
    { 15, 520 }, { 16, 586 }, { 17, 644 }, { 18, 718 },
  };
  for (size_t i = 0; i < sizeof(FITS) / sizeof(FITS[0]); i++) {
    if (FITS[i].version < QR_MIN_VERSION) continue;
    if (FITS[i].version > QR_MAX_VERSION) break;
    if (len <= FITS[i].capacity) return FITS[i].version;
  }
  return 0;   // too long for any version this project is willing to draw
}
