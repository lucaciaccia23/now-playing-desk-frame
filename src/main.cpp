// Now Playing Desk Frame
// A 4" 480x480 desk frame that shows whatever the account is playing.
//
// Board: Guition ESP32-S3-4848S040 (ESP32-S3-WROOM-1 N16R8, ST7701S panel)
// See README.md for Spotify setup and docs/troubleshooting.md if it misbehaves.

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "config.h"
#include "panel.h"
#include "ui.h"
#include "vsync.h"
#include "artcache.h"
#include "artwork.h"
#include "spotify.h"

static NowPlaying np;

// What the panel is showing.
enum Face { FACE_BOOT, FACE_TRACK, FACE_BLANK, FACE_REAUTH };
static Face face = FACE_BOOT;

// FACE_REAUTH shows a sign-in QR code. While it is up, Spotify polling stops
// and the relay is checked instead.
static uint32_t reauthUntil = 0;   // millis() when this session goes stale
static uint32_t nextClaim   = 0;   // millis() of the next relay poll

// A warning is the same QR screen, shown before the sign-in expires. It times
// out and goes back to the track.
static bool     reauthIsWarning = false;
static uint32_t nextWarnCheck   = 0;
static uint32_t lastWarnAt      = 0;   // millis(), 0 if never

// Days before expiry to start showing the warning. 0 turns it off.
#ifndef REAUTH_WARN_DAYS
#define REAUTH_WARN_DAYS 15
#endif

// How often to ask the relay whether the QR code has been used. The code
// itself never expires.
#define REAUTH_CLAIM_MS   2000UL

// How long a warning stays up, how often to check, and how often to repeat.
#define REAUTH_WARN_MS    (20UL * 1000UL)
#define WARN_CHECK_MS     (60UL * 60UL * 1000UL)
#define WARN_REPEAT_MS    (24UL * 60UL * 60UL * 1000UL)

// millis() when playback stopped, or 0 while playing. updateIdle() goes dark
// IDLE_GRACE_MS after this.
static uint32_t quietSince = 0;

// True when bgBuf no longer matches np, so waking has to fetch the cover again.
static bool artStale = true;

static uint32_t nextPoll = 0;
static uint32_t nextTick = 0;   // 1Hz progress repaint
static uint32_t consecutiveErrors = 0;

static bool connectWifi(uint32_t timeoutMs) {
  if (WiFi.status() == WL_CONNECTED) return true;

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  uint32_t deadline = millis() + timeoutMs;
  while (WiFi.status() != WL_CONNECTED && millis() < deadline) {
    delay(250);
  }
  return WiFi.status() == WL_CONNECTED;
}

// Wi-Fi may come up late (after a power cut the router is still booting), so
// keep retrying with backoff and only restart after ten minutes.
#define WIFI_RETRY_MIN_MS  5000UL
#define WIFI_RETRY_MAX_MS 60000UL
#define WIFI_GIVE_UP_MS   (10UL * 60UL * 1000UL)

static bool connectWifiPatient(uint32_t attemptMs, uint32_t giveUpMs) {
  const uint32_t deadline = millis() + giveUpMs;
  uint32_t wait = WIFI_RETRY_MIN_MS;

  for (;;) {
    if (connectWifi(attemptMs)) return true;
    if ((int32_t)(millis() - deadline) >= 0) return false;

    Serial.printf("[frame] Wi-Fi not up, retrying in %u s\n",
                  (unsigned)(wait / 1000));

    // Drop the failed association so the next attempt starts clean.
    WiFi.disconnect(true);
    delay(wait);
    if (wait < WIFI_RETRY_MAX_MS) wait *= 2;
  }
}

// The sign-in countdown needs the real date, so wait for NTP to answer.
static void waitForClock() {
  configTime(0, 0, NTP_SERVER);
  uint32_t deadline = millis() + 10000;
  while (time(nullptr) < 1000000000L && millis() < deadline) delay(200);
}

// Covers to prefetch, refilled from Spotify's queue after each track change.
// One is built per loop pass, so polling carries on in between.
static char prefetchUrls[PREFETCH_DEPTH][SPOTIFY_URL_MAX];
static int  prefetchCount = 0;
static int  prefetchDone  = 0;

// millis() when prefetching may start, or 0 if nothing is pending. Delayed
// because a track change is already the busiest moment for the bus.
static uint32_t prefetchDueAt = 0;

// True when the cover on screen came from Spotify's small image. The full one
// is fetched later and swapped in with uiArtworkOnly().
static bool artLowRes = false;

// Whether the artwork connection has been opened early for this track.
static bool artWarmed = false;

// Schedules prefetching for later and drops any plan from the previous track.
static void prefetchArm() {
  prefetchCount = prefetchDone = 0;
  prefetchDueAt = millis() + PREFETCH_DELAY_MS;
  if (!prefetchDueAt) prefetchDueAt = 1;        // 0 is the idle sentinel
}

static void prefetchPlan() {
  prefetchCount = prefetchDone = 0;
  if (PREFETCH_DEPTH <= 0) return;
  prefetchCount = spotifyQueueArt(prefetchUrls, PREFETCH_DEPTH);
}

// Builds one queued cover. True if it did work, so the loop skips its sleep.
static bool prefetchStep() {
  while (prefetchDone < prefetchCount) {
    const char *url = prefetchUrls[prefetchDone++];
    if (!*url || artCacheHas(url)) continue;      // already built, or nothing

    size_t len = 0;
    uint8_t *jpeg = spotifyFetchImage(url, &len);
    if (!jpeg) return true;                       // tried; do not retry here

    uiMarqueeHold();
    artCacheStore(url, jpeg, len);
    uiMarqueeRelease();
    free(jpeg);
    return true;
  }
  return false;
}

// One step of background cover work, if it is due. True if it did something.
// Each track change restarts the delay, so skipping quickly through tracks
// never triggers prefetching.
static bool prefetchWork(uint32_t now) {
  if (prefetchDueAt && (int32_t)(now - prefetchDueAt) >= 0) {
    // Upgrade the current cover to full resolution first, if it went up small.
    // prefetchDueAt stays set so the next pass moves on to the queue.
    if (artLowRes && np.artUrl[0]) {
      artLowRes = false;                 // one attempt; do not loop on failure
      size_t len = 0;
      uint8_t *jpeg = spotifyFetchImage(np.artUrl, &len);
      if (jpeg) {
        uiMarqueeHold();                 // pause the scroll during the decode
        const bool ok = artworkBuild(jpeg, len);
        uiMarqueeRelease();
        free(jpeg);
        if (ok) {
          // Cover only: a full repaint would restart a scrolling title.
          uiArtworkOnly();
          artCacheAdopt(np.artUrl);
          artCachePin(np.artUrl);
          Serial.println(F("[frame] cover upgraded to full resolution"));
        }
      }
      return true;
    }

    prefetchDueAt = 0;
    prefetchPlan();
    return true;              // the lookup blocked; come back on the next pass
  }
  return prefetchStep();
}

// Shows the track with the loading card while its cover downloads.
static void showTrackPending() {
  artworkPlaceholder();            // the loading card, and its ambient field
  // Laid out but not scrolling yet. showTrack() starts the scroll once the
  // cover is in.
  uiNowPlaying(np, false);
  uiBacklight(BRIGHTNESS_ACTIVE);
  face = FACE_TRACK;
  quietSince = 0;
}

static void showTrack() {
  uiNowPlaying(np);
  uiBacklight(BRIGHTNESS_ACTIVE);   // after drawing, so no flash of the old frame
  face = FACE_TRACK;
  quietSince = 0;
}

// Fetch artwork for the current track and repaint everything.
static void loadTrack() {
  size_t len = 0;
  artLowRes = false;              // belongs to the previous track
  artWarmed = false;

  // Already decoded by the prefetch: two memcpys and a repaint.
  if (artCacheApply(np.artUrl)) {
    artStale = false;
    showTrack();
    artCachePin(np.artUrl);
    // The queue lookup is slow TLS work, so schedule it for later.
    prefetchArm();
    return;
  }

  // Put the title up now; the cover follows when it arrives.
  showTrackPending();

  // Try the small cover first, because it arrives sooner.
  bool usedSmall = false;
  uint8_t *jpeg = nullptr;
  if (np.artUrlSmall[0]) {
    jpeg = spotifyFetchImage(np.artUrlSmall, &len);
    usedSmall = (jpeg != nullptr);
  }
  if (!jpeg) {
    // No small cover, or it failed: fall back to the big one.
    jpeg = spotifyFetchImage(np.artUrl, &len);
  }

  bool built = false;
  if (jpeg) {
    // Pause the scroll during the decode, which competes with it for the bus.
    uiMarqueeHold();
    built = artworkBuild(jpeg, len);
    uiMarqueeRelease();
    free(jpeg);
  }
  if (!built) {
    // A neutral backdrop rather than the previous album's cover.
    artworkNeutral();
  }
  artStale = false;
  showTrack();

  // Only full-resolution covers go in the cache, because slots are keyed by the
  // big URL and a cached small one would never be upgraded.
  artLowRes = built && usedSmall;
  if (!artLowRes) {
    artCacheAdopt(np.artUrl);
    artCachePin(np.artUrl);
  }

  // Schedule prefetching of the next covers for the quiet middle of the track.
  prefetchArm();
}

static void goDark() {
  // Buffers stay intact, so if the same track resumes, waking is just a redraw.
  uiBlank();
  face = FACE_BLANK;
}

// Nothing is playing. Start the grace clock rather than blanking at once.
static void goQuiet() {
  if (quietSince == 0) quietSince = millis();
  // Nothing has ever been on screen, so there is nothing to linger on.
  if (face == FACE_BOOT) goDark();
}

// Goes dark once playback has been stopped or paused for IDLE_GRACE_MS, so a
// short pause does not blink the screen off and on. Called once a second.
static void updateIdle() {
  if (face != FACE_TRACK) return;

  if (np.loaded && np.playing) {
    quietSince = 0;                      // music is on; no clock running
    return;
  }
  if (quietSince == 0) quietSince = millis();
  if ((uint32_t)(millis() - quietSince) >= IDLE_GRACE_MS) goDark();
}

// Returns to the normal screens after the QR code. Clears the current track so
// the next poll always repaints; a stale track could return POLL_SAME and
// leave the QR code up forever.
static void leaveModal() {
  np        = NowPlaying();
  artStale  = true;
  face      = FACE_BOOT;   // so goQuiet() blanks immediately if nothing is on
  nextPoll  = 0;
}

// Shows a sign-in QR code. `caption` says why, for the serial log. A warning
// times out; a real sign-in code stays up until it is used.
static void startReauth(const char *caption, bool warning) {
  static char url[REAUTH_URL_MAX];

  const bool shown = spotifyBeginReauth(url, sizeof(url)) &&
                     uiReauthFullScreen(url);
  if (!shown) {
    // No relay, or the URL is too long for a QR code. Go dark and log why; the
    // fix is tools/get_refresh_token.py on a PC.
    Serial.printf("[frame] %s, and no sign-in code could be shown\n", caption);
    if (warning) return;
    uiBlank();
    face = FACE_BLANK;
    nextPoll = millis() + 300000;
    return;
  }

  // Backlight on only after the code is drawn, like showTrack().
  uiBacklight(BRIGHTNESS_ACTIVE);

  face            = FACE_REAUTH;
  reauthIsWarning = warning;
  nextClaim       = millis() + REAUTH_CLAIM_MS;
  quietSince      = 0;   // so the grace clock cannot blank the code

  // Only a warning has a deadline.
  reauthUntil     = warning ? millis() + REAUTH_WARN_MS : 0;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\n[frame] booting"));

  // Keep allocations under 32KB in internal RAM. By default anything over 4KB
  // goes to PSRAM, where the TLS buffers would compete with the display for the
  // bus. The big image buffers ask for PSRAM explicitly.
  heap_caps_malloc_extmem_enable(32 * 1024);

  if (!uiBegin()) {
    Serial.println(F("[frame] display init failed"));
    // No screen to complain on, so blink the backlight as a distress signal.
    for (;;) { uiBacklight(255); delay(300); uiBacklight(0); delay(300); }
  }

  // Backlight stays off during setup: no boot screen. Status goes to serial.
  uiBacklight(0);

  if (!artworkInit()) {
    // Nothing useful to show on screen; serial says why.
    Serial.println(F("[frame] no PSRAM: reflash with memory_type qio_opi"));
    for (;;) delay(1000);
  }

  artCacheBegin();

  Serial.printf("[frame] joining %s\n", WIFI_SSID);
  if (!connectWifiPatient(30000, WIFI_GIVE_UP_MS)) {
    Serial.println(F("[frame] Wi-Fi down for ten minutes, restarting to clear the radio"));
    ESP.restart();
  }

  waitForClock();
  spotifyBegin();

  // Never signed in: go straight to the QR code.
  if (!spotifyHasAccount()) {
    Serial.println(F("[frame] no Spotify account connected"));
    startReauth("No Spotify account", false);
  }
}

void loop() {
  uint32_t now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    // Reconnect quietly, leaving the last picture on screen.
    Serial.println(F("[frame] Wi-Fi dropped, reconnecting"));

    // Pause the scroll during the blocking reconnect.
    uiMarqueeHold();

    // The frame no longer knows what is playing, so treat it as paused:
    // updateIdle() darkens the screen if the outage outlasts the grace period.
    np.playing = false;

    // Same patience as at boot, since a rebooting router takes minutes.
    if (!connectWifiPatient(20000, WIFI_GIVE_UP_MS)) {
      Serial.println(F("[frame] Wi-Fi down for ten minutes, restarting to clear the radio"));
      ESP.restart();
    }
    uiMarqueeRelease();
    nextPoll = 0;                 // poll immediately once we are back
    return;
  }

  // While the QR code is up, check the relay instead of polling Spotify.
  if (face == FACE_REAUTH) {
    if ((int32_t)(now - nextClaim) >= 0) {
      nextClaim = now + REAUTH_CLAIM_MS;
      switch (spotifyClaimReauth()) {
        case REAUTH_DONE:
          Serial.println(F("[frame] re-authorised, resuming"));
          leaveModal();
          break;

        case REAUTH_FAILED:
          // The code is spent either way, so this session is over.
          Serial.println(F("[frame] re-authorisation failed"));
          if (reauthIsWarning) {
            // Only a warning: the current sign-in still works, so give the
            // screen back and remind again tomorrow.
            leaveModal();
          } else {
            startReauth("Sign-in did not go through", false);
          }
          break;

        case REAUTH_PENDING:
          break;
      }
    }

    // Warnings time out; a sign-in code has no deadline.
    if (face == FACE_REAUTH && reauthIsWarning &&
        (int32_t)(now - reauthUntil) >= 0) {
      // Warning ignored. Ask again tomorrow.
      Serial.println(F("[frame] renewal reminder dismissed"));
      leaveModal();
    }

    delay(20);
    return;
  }

  if ((int32_t)(now - nextPoll) >= 0) {
    PollResult r = spotifyPoll(np);

    // Poll slowest when dark. POLL_MS_PLAYING is the minimum for every state.
    const uint32_t base = (face == FACE_BLANK) ? POLL_MS_DARK
                          : np.playing ? POLL_MS_PLAYING
                          : np.loaded ? POLL_MS_PAUSED
                                      : POLL_MS_IDLE;
    nextPoll = millis() + max(base, (uint32_t)POLL_MS_PLAYING);

    switch (r) {
      case POLL_NEW_TRACK:
        Serial.printf("[frame] %s  --  %s\n", np.title, np.artist);
        loadTrack();
        consecutiveErrors = 0;
        break;

      case POLL_NEW_STATE:
        // Pause, resume or seek. np.loaded tells a paused track apart from
        // nothing playing.
        if (!np.loaded) {
          goQuiet();
        } else if (artStale) {
          loadTrack();
        } else if (face != FACE_TRACK) {
          showTrack();                  // waking from dark, so it must repaint
        }
        // Otherwise the same track is already on screen. A full repaint here
        // would show as a black flash; updateIdle() handles the pause.
        consecutiveErrors = 0;
        break;

      case POLL_IDLE:
        goQuiet();
        consecutiveErrors = 0;
        break;

      case POLL_SAME:
        consecutiveErrors = 0;
        break;

      case POLL_LATER:
        // Not an error, so it must not count toward the reboot below.
        nextPoll = millis() + spotifyWaitMs();
        consecutiveErrors = 0;
        break;

      case POLL_ERROR:
        // The 180-day sign-in has expired: show the QR code instead of retrying.
        if (spotifyNeedsReauth()) {
          startReauth("Spotify sign-in expired", false);
          consecutiveErrors = 0;          // never reboot over this
          break;
        }
        consecutiveErrors++;
        // Back off, up to 30 s. Written out because Arduino defines min() as
        // a macro.
        {
          uint32_t backoff = consecutiveErrors * 2000;
          if (backoff > 30000) backoff = 30000;
          nextPoll = millis() + backoff;
        }

        // Treat a failed poll as a pause: the track and cover stay, the grace
        // clock starts, and a recovery within a minute is invisible.
        np.playing = false;

        if (consecutiveErrors >= 40) {   // roughly 15 minutes of failure
          Serial.println(F("[frame] giving up, restarting"));
          ESP.restart();
        }
        break;
    }
  }

  if ((int32_t)(now - nextTick) >= 0) {
    nextTick = now + 1000;

    updateIdle();

    // A few seconds before the track ends, open the artwork connection so the
    // next cover's TLS handshake does not land on the track change. This
    // track's cover URL is on the same host as the next one's.
    if (ART_WARM_MS && !artWarmed && face == FACE_TRACK && np.playing &&
        np.durationMs && np.artUrl[0]) {
      const uint32_t pos = spotifyProgressNow(np);
      if (pos < np.durationMs && np.durationMs - pos <= ART_WARM_MS) {
        artWarmed = true;
        spotifyWarmArtConn(np.artUrlSmall[0] ? np.artUrlSmall : np.artUrl);
      }
    }

#if REAUTH_WARN_DAYS > 0
    // Show the renewal reminder before the sign-in expires, but only over a lit
    // track, never on a dark screen at night.
    if (face == FACE_TRACK && (int32_t)(now - nextWarnCheck) >= 0) {
      nextWarnCheck = now + WARN_CHECK_MS;

      const int left = spotifyAuthDaysLeft();
      const bool due = lastWarnAt == 0 ||
                       (uint32_t)(now - lastWarnAt) >= WARN_REPEAT_MS;

      // -1 means unknown (a token from config.h), so no reminder.
      if (left >= 0 && left <= REAUTH_WARN_DAYS && due) {
        char msg[64];
        if (left <= 0) snprintf(msg, sizeof(msg), "Spotify sign-in expires today");
        else if (left == 1) snprintf(msg, sizeof(msg), "Spotify sign-in expires tomorrow");
        else snprintf(msg, sizeof(msg), "Spotify sign-in expires in %d days", left);

        lastWarnAt = now;
        startReauth(msg, true);
      }
    }
#endif
  }

  // Prefetch upcoming covers, but only when no poll is due.
  if ((int32_t)(now - nextPoll) < 0 && prefetchWork(now)) return;

  // The marquee runs on its own task, so the loop only needs to poll.
  delay(20);
}
