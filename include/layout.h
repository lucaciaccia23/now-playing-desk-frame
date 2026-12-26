#pragma once
#include "panel.h"
#include "config.h"
// Every geometry and colour constant the on-screen layout uses.

// ---- Ambient backdrop ------------------------------------------------------
// A colour field built from the cover's colours and shown behind it.

// The cover is averaged to AMB_GRID x AMB_GRID colours, which are blended
// across the panel. 2 looks flat; above 6 it looks like a blurred copy.
#define AMB_GRID 4

// Averaging pulls colours toward grey, so saturation is pushed back up.
// 256 is unchanged; 400 is about +55%.
#define AMB_SATURATION 400

// Backdrop brightness, out of 256. Low enough that white text stays readable
// and the cover stays the brightest thing on screen. If the backdrop
// shimmers, lower this to about 85.
#define AMB_LEVEL 120

// ---- The stack -------------------------------------------------------------
// Cover, title, then artist, centred as one block. Gaps are measured from
// baseline to cap line, ignoring descenders, because that is the gap the eye
// reads. Everything below is derived from ART_SIZE and the gaps.

#define ART_SIZE 343
#define ART_X    ((SCREEN_W - ART_SIZE) / 2)

// Spotify's design guidelines require rounded artwork corners: 4px on small
// devices. https://developer.spotify.com/documentation/design
#define ART_RADIUS 4

// Cap heights in pixels. The fonts are generated at exactly these sizes.
#define TITLE_CAP   19
#define ARTIST_CAP  14

#define GAP_ART_TITLE    28   // cover's bottom edge to the title's cap line
#define GAP_TITLE_ARTIST 20   // title's baseline to the artist's cap line

#define STACK_H (ART_SIZE + GAP_ART_TITLE + TITLE_CAP + \
                 GAP_TITLE_ARTIST + ARTIST_CAP)

// Equal air above the cover and below the artist's baseline.
#define ART_Y       ((SCREEN_H - STACK_H) / 2)
#define TITLE_BASE  (ART_Y + ART_SIZE + GAP_ART_TITLE + TITLE_CAP)
#define ARTIST_BASE (TITLE_BASE + GAP_TITLE_ARTIST + ARTIST_CAP)

// ---- Artwork placeholder ---------------------------------------------------
// The loading card shown until a cover arrives. Its shape is drawn in
// placeholder.cpp; only its two colours are here, with the palette.

// ---- Explicit badge --------------------------------------------------------
// The grey "E" square Spotify shows beside explicit tracks. The badge and the
// title are centred together as one group.

// Proportions copied from an iOS lock screen, scaled to the title's cap height.
#define EXP_SIZE   TITLE_CAP   // the badge spans the capitals exactly
// Gap between the title's last letter and the badge: 13/24 of the cap height.
// Scaled from the cap height because aaTextWidth() measures advance widths,
// not ink, so it cannot measure this gap.
#define EXP_GAP_FOR(cap)  ((cap) * 13 / 24)
#define EXP_GAP     EXP_GAP_FOR(TITLE_CAP)   // 10 at a 19px cap

// Centres the badge on the cap band, so it runs from cap line to baseline.
#define EXP_TOP(baseline, cap) ((baseline) - (((cap) + EXP_SIZE) / 2))

#define C_EXP_BOX   C_TITLE

// Width a line may use before it scrolls, or is cut with "..." if it cannot
// scroll. Wider than the cover so long titles are not cut short.
#define TITLE_MAX_W  (SCREEN_W - 40)
#define ARTIST_MAX_W (SCREEN_W - 56)
// A line only slightly too wide may use half the side margin and stay still,
// because scrolling it a few pixels looks like the panel twitching.
#define SQUEEZE_W(maxW)  (SCREEN_W - (SCREEN_W - (maxW)) / 2)
#define TITLE_SQUEEZE_W  SQUEEZE_W(TITLE_MAX_W)    // 460
#define ARTIST_SQUEEZE_W SQUEEZE_W(ARTIST_MAX_W)   // 452

// ---- Marquee ---------------------------------------------------------------
// A line too long for its window slides left, pauses, slides back and pauses
// again. Lines that fit never move.

// Average slide speed in pixels per second. The easing peaks at 1.5x this.
#ifndef MARQ_SPEED
#define MARQ_SPEED 20
#endif

// How long the line pauses at each end, so the start of a title is readable.
#ifndef MARQ_HOLD_MS
#define MARQ_HOLD_MS 1800
#endif

// There is no frame-rate setting: the marquee task wakes on every vertical
// sync and repaints only when the line's position has changed.

// The strip of panel one line owns and repaints. MARQ_DESC leaves room for
// descenders (g, y); MARQ_PAD adds slack so no antialiasing is left behind.
#define MARQ_PAD   3
#define MARQ_DESC  8
#define MARQ_BAND_H(cap) ((cap) + MARQ_DESC + 2 * MARQ_PAD)
#define MARQ_BAND_TOP(baseline, cap) ((baseline) - (cap) - MARQ_PAD)

// Longest the slide may be held still (see uiMarqueeHold()). Longer than the
// slowest JPEG decode, so a hold that is never released cannot freeze a title.
#define MARQ_HOLD_CAP_MS 4000

// ---- Colours, RGB565 -------------------------------------------------------
// Title and artist greys sampled from an iOS lock screen. Pure white looks too
// harsh against the backdrop.
#define C_TITLE   0xEF7D   // (236,236,236), the song title
#define C_DIM     0xAD75   // (171,173,170), the artist

#define C_WHITE   0xFFFF   // the sign-in screen's background

// The loading card (a little lighter than the backdrop) and the glyph on it.
#define C_PH_PANEL 0x2104
#define C_PH_MARK  0xAD55

// ---- Re-authorisation QR code ----------------------------------------------
// Shown when Spotify's 180-day sign-in lapses (see spotify.h). Always dark on
// white, because many phone QR decoders do not read inverted codes.

#define QR_QUIET         4   // quiet-zone modules, as the QR spec requires
#define QR_MIN_SCALE     3   // px per module below which phones start failing

// QR versions allowed. 10 to 18 covers every sign-in URL this can build; the
// exact version is picked at run time from the URL's length.
#define QR_MIN_VERSION  10
#define QR_MAX_VERSION  18
