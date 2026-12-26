#pragma once
#include <Arduino.h>

// What the account is playing. progressMs is as of syncedAt; call
// spotifyProgressNow() for the current position.
struct NowPlaying {
  bool     loaded    = false;   // we have a track, playing or paused
  bool     playing   = false;   // transport is actually running
  bool     explicitTrack = false;  // `explicit` is a C++ keyword
  char     id[48]    = {0};
  char     title[160]= {0};
  char     artist[192]={0};
  char     album[160]= {0};
  char     artUrl[256]={0};
  // The same cover at about 300px, which downloads much faster than the 640px
  // one. Empty when Spotify offers only one size.
  char     artUrlSmall[256]={0};
  uint32_t durationMs = 0;
  uint32_t progressMs = 0;
  uint32_t syncedAt   = 0;      // millis() when progressMs was read
};

enum PollResult {
  POLL_SAME,        // same track, same transport state, nothing to repaint
  POLL_NEW_TRACK,   // different track: refetch artwork, full repaint
  POLL_NEW_STATE,   // play/pause flipped, or a seek landed: repaint chrome
  POLL_IDLE,        // Spotify returned 204, nothing is playing anywhere
  POLL_ERROR,       // network or auth failure; caller should keep last frame
  POLL_LATER        // not a fault: Spotify asked us to come back later
};

void       spotifyBegin();

// True once Spotify has rejected the refresh token. Tokens expire 180 days
// after sign-in, so a person has to scan a new sign-in code.
bool       spotifyNeedsReauth();

// False when there is no usable refresh token. A local check, no network.
bool       spotifyHasAccount();
PollResult spotifyPoll(NowPlaying &np);

// After POLL_LATER, how long to wait before the next poll, in ms. Reading it
// clears it.
uint32_t   spotifyWaitMs();

uint32_t   spotifyProgressNow(const NowPlaying &np);

// Longest artwork URL the frame will carry, matching NowPlaying::artUrl.
#define SPOTIFY_URL_MAX 256

// Artwork URLs for the next few queued tracks, without duplicates. Returns
// how many were written (0 if nothing is queued or the request failed).
int spotifyQueueArt(char urls[][SPOTIFY_URL_MAX], int max);

// Downloads the JPEG at artUrl into a PSRAM buffer. Caller frees with free().
// Returns nullptr on failure. Sets *outLen to the byte count.
uint8_t   *spotifyFetchImage(const char *url, size_t *outLen);

// Opens the TLS connection to the artwork server early, so the next
// spotifyFetchImage() skips the slow handshake. True if connected.
bool       spotifyWarmArtConn(const char *url);

// ---------------------------------------------------------------------------
// Re-authorisation
//
// Spotify only redirects to HTTPS or loopback addresses, so the frame cannot
// receive its own sign-in callback. Instead it shows a QR code, the phone
// signs in, and a small relay (relay/) holds the code briefly while the frame
// polls for it. PKCE means only this frame can redeem that code.

// Longest sign-in URL this builds (room for a 64-character relay host).
#define REAUTH_URL_MAX 480

enum ReauthResult {
  REAUTH_PENDING,   // nobody has scanned it yet
  REAUTH_DONE,      // exchanged and stored; the caller can resume polling
  REAUTH_FAILED     // refused outright, so start a new session
};

// Starts a sign-in session and writes the URL for the QR code. False if no
// relay is configured, the URL does not fit, or random generation failed.
bool spotifyBeginReauth(char *urlOut, size_t outSize);

// Asks the relay once whether the code has been used. Call every couple of
// seconds; "not yet" comes back as REAUTH_PENDING.
ReauthResult spotifyClaimReauth();

// Whole days until the sign-in expires, or -1 if unknown (a token pasted into
// config.h has no issue date).
int spotifyAuthDaysLeft();
