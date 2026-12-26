#pragma once
#include <stdint.h>

// Draws the explicit-track "E" badge, antialiased, into a raw RGB565 buffer.
// The E is cut out so the backdrop shows through, so draw the backdrop first.
void explicitBadge(uint16_t *fb, int fbW, int fbH,
                   int x, int y, int size, uint16_t colour);
