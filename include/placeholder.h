#pragma once
#include <stdint.h>

// Draws the "cover is still downloading" card into a square RGB565 buffer of
// `size` pixels. Everything scales with size.
void placeholderCard(uint16_t *dst, int size, uint16_t panel, uint16_t mark);
