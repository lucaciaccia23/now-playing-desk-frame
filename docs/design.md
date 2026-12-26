# Design

Why the screen looks the way it does.

## Spotify's design rules

Spotify's
[design guidelines](https://developer.spotify.com/documentation/design)
decided most of the layout:

| Rule | What the frame does |
|---|---|
| Round the artwork corners | 4px corners (`ART_RADIUS`) |
| Don't crop the artwork | The square cover is shown whole |
| No overlays or blur on the artwork | The text sits below the cover, not on it |
| Keep titles legible | Long titles scroll instead of being cut off |
| Show the Spotify logo | **Not done yet** |

## Fonts

The title and artist use **[Inter](https://rsms.me/inter/)**, an open font
(SIL Open Font License, in `assets/fonts/`). `tools/make_font.py` turns it into
smooth, antialiased text for the firmware.

## Polling

The frame keeps one connection to Spotify open instead of reconnecting for
every poll, because each new secure connection costs about a second of CPU. It
polls once a second while music is on screen.

## The explicit badge

Explicit tracks get a small "E" box after the title, sized to match the iOS
lock screen.

## Long titles

A title or artist too wide for the screen slides across and back, the way a
phone lock screen does. Lines that fit stay still. `MARQ_SPEED` and
`MARQ_HOLD_MS` in `config.h` set the speed and the pause at each end.

## The backdrop

Spotify gives no colour information, so the frame takes the cover's main
colours and blends them across the background, keeping it darker than the
cover so the text stays readable.

## The layout

The positions of the cover, title and artist in `include/layout.h` are worked
out from the cover size, `ART_SIZE`, so changing that one number recentres
them.
