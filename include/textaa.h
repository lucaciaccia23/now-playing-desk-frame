#pragma once
#include <stdint.h>

#include "font_aa.h"

// Antialiased text, blended into a raw RGB565 buffer (the panel framebuffer
// or a marquee band). Draw the backdrop first. Ink off the buffer is skipped.

// Width of a UTF-8 string in whole pixels, exactly as aaDrawTextSub draws it.
int aaTextWidth(const AaFont &f, const char *utf8);

// Draws text with x in sixteenths of a pixel (see textaa.cpp).
void aaDrawTextSub(uint16_t *fb, int fbW, int fbH,
                   const AaFont &f, const char *utf8,
                   int x16, int baseline, uint16_t colour);

// The rows aaDrawTextSub can touch for this font: top row and height.
void aaRowSpan(const AaFont &f, int baseline, int *y0, int *h);
