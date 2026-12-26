#include "spotify.h"
#include "config.h"
#include "pkce.h"
#include "spotify_roots.h"

#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>

// Relay for the QR sign-in. Empty turns the QR sign-in off.
#ifndef SPOTIFY_RELAY_URL
#define SPOTIFY_RELAY_URL ""
#endif

// Spotify's refresh token lifetime.
#define REFRESH_TOKEN_DAYS 180

static Preferences prefs;

static char     accessToken[512]  = {0};
static uint32_t tokenExpiresAt    = 0;    // millis() deadline
static char     refreshToken[256] = {0};
static bool     needsReauth       = false;

// How long Spotify last asked us to wait, in ms. Cleared when read.
static uint32_t pollWaitMs        = 0;

// Bounds on that wait: the minimum stops a zero causing a busy loop, and the
// maximum checks again every hour.
#define WAIT_MIN_MS      5000UL
#define WAIT_DEFAULT_MS 30000UL
#define WAIT_MAX_MS   3600000UL

// When the stored token was issued (epoch seconds), or 0 if unknown.
static uint32_t authorisedAt      = 0;

// Live only while a re-authorisation QR code is on screen.
static char     reauthVerifier[48] = {0};
static char     reauthState[24]    = {0};

bool spotifyNeedsReauth() { return needsReauth; }
bool spotifyHasAccount()  { return refreshToken[0] != 0 && !needsReauth; }

uint32_t spotifyWaitMs() {
  const uint32_t ms = pollWaitMs;
  pollWaitMs = 0;              // cleared once read
  return ms;
}

// Every TLS connection is configured here. Certificate checking matters: the
// token request carries the refresh token, and without verification anyone
// on the network path could read it.
static void secureClient(WiFiClientSecure &client) {
#if TLS_VERIFY
  client.setCACert(SPOTIFY_ROOT_CAS);
#else
  client.setInsecure();
#endif
  client.setTimeout(10000);
}

static void saveRefreshToken(const char *tok) {
  if (!tok || !*tok) return;
  if (strcmp(tok, refreshToken) == 0) return;
  strlcpy(refreshToken, tok, sizeof(refreshToken));
  prefs.putString("refresh", refreshToken);
  Serial.println(F("[spotify] stored a rotated refresh token"));
}

void spotifyBegin() {
  prefs.begin("spotify", false);

  // The config.h token is only a seed. Spotify can rotate the refresh token, so
  // the copy saved in flash (NVS) wins when there is one.
  String stored = prefs.getString("refresh", "");
  if (stored.length() > 0) {
    strlcpy(refreshToken, stored.c_str(), sizeof(refreshToken));
  } else {
    strlcpy(refreshToken, SPOTIFY_REFRESH_TOKEN, sizeof(refreshToken));
    prefs.putString("refresh", refreshToken);
  }

  // 0 when the token came from config.h.
  authorisedAt = prefs.getUInt("authAt", 0);
}

static bool refreshAccessToken() {
  // No token: same result as an expired one, without the network round trip.
  if (refreshToken[0] == 0) {
    needsReauth = true;
    Serial.println(F("[spotify] no refresh token stored; sign-in required"));
    return false;
  }

  WiFiClientSecure client;
  secureClient(client);

  HTTPClient https;
  if (!https.begin(client, "https://accounts.spotify.com/api/token")) return false;

  https.addHeader("Content-Type", "application/x-www-form-urlencoded");

  // With PKCE the frame is a public client: client_id goes in the body and
  // there is no Authorization header, or Spotify rejects the request.
  String body = "grant_type=refresh_token&refresh_token=";
  body += refreshToken;
  body += "&client_id=" SPOTIFY_CLIENT_ID;

  int code = https.POST(body);
  if (code != 200) {
    String err = https.getString();
    Serial.printf("[spotify] token refresh failed, HTTP %d: %s\n", code, err.c_str());
    https.end();
    // 400 invalid_grant: the 180-day sign-in expired or was revoked. Retrying
    // cannot fix it.
    if (code == 400 && err.indexOf("invalid_grant") >= 0) {
      needsReauth = true;
      Serial.println(F("[spotify] refresh token rejected: re-authorisation required"));
    }
    return false;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, https.getStream());
  https.end();
  if (err) {
    Serial.printf("[spotify] token JSON error: %s\n", err.c_str());
    return false;
  }

  const char *tok = doc["access_token"];
  if (!tok) return false;
  strlcpy(accessToken, tok, sizeof(accessToken));
  needsReauth = false;

  // Renew a minute early so a poll never races the expiry.
  uint32_t ttl = doc["expires_in"] | 3600;
  tokenExpiresAt = millis() + (ttl - 60) * 1000UL;

  saveRefreshToken(doc["refresh_token"] | "");
  Serial.printf("[spotify] access token good for %u s\n", ttl);
  return true;
}

static bool ensureToken() {
  if (accessToken[0] && (int32_t)(tokenExpiresAt - millis()) > 0) return true;
  return refreshAccessToken();
}

// ---------------------------------------------------------------------------
// Re-authorisation (see spotify.h)

static const char REAUTH_SCOPES[] =
    "user-read-currently-playing%20user-read-playback-state";

// Percent-encodes everything except RFC 3986 unreserved characters. Used for
// the redirect URI, which must match the one registered with Spotify exactly.
static size_t urlEncode(const char *in, char *out, size_t outSize) {
  // Not named HEX, because Arduino's Print.h #defines HEX.
  static const char kHexDigits[] = "0123456789ABCDEF";
  size_t n = 0;
  for (; *in; in++) {
    unsigned char c = (unsigned char)*in;
    bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                 c == '.' || c == '~';
    if (plain) {
      if (n + 2 > outSize) return 0;
      out[n++] = (char)c;
    } else {
      if (n + 4 > outSize) return 0;
      out[n++] = '%';
      out[n++] = kHexDigits[c >> 4];
      out[n++] = kHexDigits[c & 0x0F];
    }
  }
  if (n >= outSize) return 0;
  out[n] = 0;
  return n;
}

bool spotifyBeginReauth(char *urlOut, size_t outSize) {
  if (!urlOut || outSize == 0) return false;
  urlOut[0] = 0;

  if (SPOTIFY_RELAY_URL[0] == 0) {
    Serial.println(F("[spotify] no SPOTIFY_RELAY_URL set, so there is no QR "
                     "code to show; see relay/README.md"));
    return false;
  }

  char challenge[48];
  if (!pkcePair(reauthVerifier, sizeof(reauthVerifier),
                challenge, sizeof(challenge))) {
    Serial.println(F("[spotify] could not generate a PKCE pair"));
    return false;
  }
  if (!pkceState(reauthState, sizeof(reauthState))) {
    Serial.println(F("[spotify] could not generate a state"));
    return false;
  }

  char redirect[160];
  if (urlEncode(SPOTIFY_RELAY_URL "/c", redirect, sizeof(redirect)) == 0) {
    Serial.println(F("[spotify] SPOTIFY_RELAY_URL is too long to encode"));
    return false;
  }

  int n = snprintf(urlOut, outSize,
                   "https://accounts.spotify.com/authorize"
                   "?client_id=" SPOTIFY_CLIENT_ID
                   "&response_type=code"
                   "&redirect_uri=%s"
                   "&scope=%s"
                   "&code_challenge_method=S256"
                   "&code_challenge=%s"
                   "&state=%s",
                   redirect, REAUTH_SCOPES, challenge, reauthState);
  if (n < 0 || (size_t)n >= outSize) {
    urlOut[0] = 0;
    Serial.println(F("[spotify] authorize URL did not fit"));
    return false;
  }

  // The URL is not logged: it contains the state, which works as a claim key.
  Serial.printf("[spotify] re-authorisation open, %d bytes to encode\n", n);
  return true;
}

// Redeems the code. The verifier is only ever sent here, to Spotify.
static bool exchangeCode(const char *code) {
  WiFiClientSecure client;
  secureClient(client);

  HTTPClient https;
  if (!https.begin(client, "https://accounts.spotify.com/api/token")) return false;
  https.addHeader("Content-Type", "application/x-www-form-urlencoded");

  char redirect[160];
  if (urlEncode(SPOTIFY_RELAY_URL "/c", redirect, sizeof(redirect)) == 0) {
    https.end();
    return false;
  }

  String body = "grant_type=authorization_code&code=";
  body += code;
  body += "&redirect_uri=";
  body += redirect;
  body += "&client_id=" SPOTIFY_CLIENT_ID "&code_verifier=";
  body += reauthVerifier;

  int rc = https.POST(body);
  if (rc != 200) {
    // Error bodies can echo parameters back, so only the status is logged.
    Serial.printf("[spotify] code exchange failed, HTTP %d\n", rc);
    https.end();
    return false;
  }

  JsonDocument doc;
  DeserializationError jerr = deserializeJson(doc, https.getStream());
  https.end();
  if (jerr) {
    Serial.printf("[spotify] exchange JSON error: %s\n", jerr.c_str());
    return false;
  }

  const char *fresh  = doc["refresh_token"];
  const char *access = doc["access_token"];
  if (!fresh || !*fresh || !access) {
    Serial.println(F("[spotify] exchange returned no tokens"));
    return false;
  }

  saveRefreshToken(fresh);
  strlcpy(accessToken, access, sizeof(accessToken));
  uint32_t ttl = doc["expires_in"] | 3600;
  tokenExpiresAt = millis() + (ttl - 60) * 1000UL;
  needsReauth = false;

  // Record when the 180 days started. setup() syncs NTP first; 0 if it failed.
  time_t now = time(nullptr);
  authorisedAt = (now > 1000000000L) ? (uint32_t)now : 0;
  prefs.putUInt("authAt", authorisedAt);

  // The verifier has done its job.
  memset(reauthVerifier, 0, sizeof(reauthVerifier));
  memset(reauthState, 0, sizeof(reauthState));

  Serial.println(F("[spotify] re-authorised"));
  return true;
}

ReauthResult spotifyClaimReauth() {
  if (!reauthState[0]) return REAUTH_FAILED;

  WiFiClientSecure client;
  secureClient(client);

  char url[224];
  snprintf(url, sizeof(url), SPOTIFY_RELAY_URL "/claim?state=%s", reauthState);

  HTTPClient https;
  if (!https.begin(client, url)) return REAUTH_PENDING;
  int rc = https.GET();

  // 404 means nobody has scanned yet. Other failures are treated the same way
  // rather than ending the session.
  if (rc != 200) {
    https.end();
    return REAUTH_PENDING;
  }

  JsonDocument doc;
  DeserializationError jerr = deserializeJson(doc, https.getStream());
  https.end();
  if (jerr) return REAUTH_PENDING;

  const char *code = doc["code"];
  if (!code || !*code) return REAUTH_PENDING;

  // The relay deletes the code as it hands it over, so there is one attempt.
  return exchangeCode(code) ? REAUTH_DONE : REAUTH_FAILED;
}

int spotifyAuthDaysLeft() {
  if (authorisedAt == 0) return -1;
  time_t now = time(nullptr);
  if (now < 1000000000L) return -1;

  int32_t elapsed = (int32_t)(((uint32_t)now - authorisedAt) / 86400);
  return REFRESH_TOKEN_DAYS - elapsed;
}

// The now-playing response is large (mostly available_markets lists). The
// filter keeps only these fields, which keeps peak heap use small.
static void buildFilter(JsonDocument &f) {
  f["is_playing"]             = true;
  f["progress_ms"]            = true;
  f["currently_playing_type"] = true;

  JsonObject item = f["item"].to<JsonObject>();
  item["id"]          = true;
  item["name"]        = true;
  item["duration_ms"] = true;
  item["explicit"]    = true;
  item["artists"][0]["name"]          = true;
  item["album"]["name"]               = true;
  item["album"]["images"][0]["url"]   = true;
  item["album"]["images"][0]["width"] = true;
  // Podcast episodes carry artwork and a show name at a different depth.
  item["images"][0]["url"]   = true;
  item["images"][0]["width"] = true;
  item["show"]["name"]       = true;
}

// Spotify serves art at 640, 300 and 64 px. Picks the smallest one at least
// `wanted` wide, so the image is always scaled down, never up.
static const char *pickImage(JsonArrayConst images, int wanted) {
  const char *best = nullptr;
  int bestW = 0;
  for (JsonObjectConst img : images) {
    int w = img["width"] | 0;
    const char *u = img["url"];
    if (!u) continue;
    bool better = (best == nullptr)
               || (bestW < wanted && w > bestW)
               || (w >= wanted && w < bestW);
    if (better) { best = u; bestW = w; }
  }
  return best;
}

// One TLS connection to api.spotify.com, kept open between polls to save a
// full handshake (about a second of CPU) each time. Both objects must outlive
// each call because HTTPClient keeps a pointer to the client.
static WiFiClientSecure apiClient;
static HTTPClient       apiHttp;
static bool             apiReady = false;

static const char *POLL_URL =
    "https://api.spotify.com/v1/me/player/currently-playing"
    "?additional_types=track,episode";

static void apiReset() {
  apiHttp.end();
  apiClient.stop();
  apiReady = false;
}

// Returns an HTTP status, or a negative HTTPClient transport error.
static int apiGet(const char *url) {
  if (!apiReady) {
    secureClient(apiClient);
    apiHttp.setReuse(true);          // keep the socket open after end()
    // Once, not per poll: collectHeaders reallocates its key array each call.
    static const char *collect[] = {"Retry-After"};
    apiHttp.collectHeaders(collect, 1);
    apiReady = true;
  }

  if (!apiHttp.begin(apiClient, url)) return -1000;

  // addHeader replaces an existing header of the same name, so a reused
  // connection does not pile up Authorization lines.
  char auth[540];
  snprintf(auth, sizeof(auth), "Bearer %s", accessToken);
  apiHttp.addHeader("Authorization", auth);

  return apiHttp.GET();
}

// ---------------------------------------------------------------------------
// Upcoming tracks, for prefetching their covers. The queue is only a guess:
// shuffle or autoplay can change it, which costs one wasted download.
static const char *QUEUE_URL = "https://api.spotify.com/v1/me/player/queue";

int spotifyQueueArt(char urls[][SPOTIFY_URL_MAX], int max) {
  if (max <= 0) return 0;
  if (!ensureToken()) return 0;

  int code = apiGet(QUEUE_URL);
  if (code <= 0) {
    // The kept-alive socket may have closed: retry once on a fresh one.
    apiReset();
    code = apiGet(QUEUE_URL);
  }
  if (code != 200) {
    if (code != 204) Serial.printf("[spotify] queue HTTP %d\n", code);
    // After a transport error the socket is dead, but end() keeps it open and
    // the next connect fails with a misleading certificate error. Reset it.
    if (code <= 0) apiReset(); else apiHttp.end();
    return 0;
  }

  // The full queue response is tens of KB; keep one image URL per track.
  // ArduinoJson applies the filter at index 0 to every array element.
  JsonDocument filter;
  filter["queue"][0]["album"]["images"][0]["url"]   = true;
  filter["queue"][0]["album"]["images"][0]["width"] = true;
  filter["queue"][0]["images"][0]["url"]            = true;   // episodes
  filter["queue"][0]["images"][0]["width"]          = true;

  JsonDocument doc;
  DeserializationError jerr;
  {
    jerr = deserializeJson(doc, apiHttp.getStream(),
                           DeserializationOption::Filter(filter));
  }
  apiHttp.end();

  if (jerr) {
    Serial.printf("[spotify] queue JSON error: %s\n", jerr.c_str());
    return 0;
  }

  JsonArrayConst q = doc["queue"];
  if (q.isNull()) return 0;

  int n = 0;
  for (JsonObjectConst item : q) {
    if (n >= max) break;
    JsonArrayConst images = item["album"]["images"];
    if (images.isNull()) images = item["images"];
    if (images.isNull()) continue;
    const char *art = pickImage(images, 640);
    if (!art || !*art) continue;

    // Skip duplicates: several queued tracks are often from one album.
    bool dup = false;
    for (int i = 0; i < n; i++) if (strcmp(urls[i], art) == 0) { dup = true; break; }
    if (dup) continue;

    strlcpy(urls[n], art, SPOTIFY_URL_MAX);
    n++;
  }
  return n;
}

PollResult spotifyPoll(NowPlaying &np) {
  if (!ensureToken()) return POLL_ERROR;

  HTTPClient &https = apiHttp;
  int code = apiGet(POLL_URL);

  // The server can close a kept-alive socket at any time, which shows up as a
  // negative error. Reconnect and try once more.
  if (code < 0) {
    apiReset();
    code = apiGet(POLL_URL);
  }

  if (code == 204) {                  // authenticated fine, nothing playing
    https.end();
    bool was = np.loaded;
    np.loaded = np.playing = false;
    return was ? POLL_NEW_STATE : POLL_IDLE;
  }
  // Error responses leave an unread body that would corrupt the next response
  // on a reused socket, so those paths reset the connection.
  if (code == 401) {                  // token died early; force one refresh
    apiReset();
    accessToken[0] = 0;
    return POLL_ERROR;
  }
  if (code == 429) {
    // Spotify says when to come back. The caller reschedules.
    const int hdr = https.header("Retry-After").toInt();

    uint32_t wait = (hdr > 0) ? (uint32_t)hdr * 1000UL : WAIT_DEFAULT_MS;
    if (wait < WAIT_MIN_MS) wait = WAIT_MIN_MS;
    if (wait > WAIT_MAX_MS) wait = WAIT_MAX_MS;
    pollWaitMs = wait;

    Serial.printf("[spotify] next poll in %us\n", (unsigned)(wait / 1000));
    apiReset();
    return POLL_LATER;
  }
  if (code != 200) {
    Serial.printf("[spotify] poll HTTP %d\n", code);
    apiReset();
    return POLL_ERROR;
  }

  JsonDocument filter;
  buildFilter(filter);

  JsonDocument doc;
  DeserializationError err;
  {
    err = deserializeJson(doc, https.getStream(),
                          DeserializationOption::Filter(filter));
  }
  if (err) {
    // The filter can stop reading early and leave bytes on the socket. Reset.
    Serial.printf("[spotify] poll JSON error: %s\n", err.c_str());
    apiReset();
    return POLL_ERROR;
  }

  // Reuse the socket only when the response had a Content-Length. A chunked
  // response leaves framing bytes behind, since getStream() is the raw socket.
  if (https.getSize() >= 0) https.end();
  else                      apiReset();

  JsonObjectConst item = doc["item"];
  if (item.isNull()) {                // an ad, or a local file with no metadata
    bool was = np.loaded;
    np.loaded = np.playing = false;
    return was ? POLL_NEW_STATE : POLL_IDLE;
  }

  const char *id = item["id"] | "";
  bool newTrack = strcmp(id, np.id) != 0;

  bool wasPlaying = np.playing;

  uint32_t reported = doc["progress_ms"] | 0;
  // A jump the local clock cannot explain means someone seeked. Not abs():
  // Arduino's abs() macro would call spotifyProgressNow() twice.
  int32_t drift = (int32_t)reported - (int32_t)spotifyProgressNow(np);
  bool seeked = np.loaded && !newTrack && (drift > 3000 || drift < -3000);

  np.playing    = doc["is_playing"] | false;
  np.explicitTrack = item["explicit"] | false;
  np.loaded     = true;
  np.progressMs = reported;
  np.syncedAt   = millis();
  np.durationMs = item["duration_ms"] | 0;

  if (newTrack) {
    strlcpy(np.id,    id,                sizeof(np.id));
    strlcpy(np.title, item["name"] | "", sizeof(np.title));

    // Join every credited artist ("Skrillex, Diplo").
    np.artist[0] = 0;
    JsonArrayConst artists = item["artists"];
    if (!artists.isNull()) {
      for (JsonObjectConst a : artists) {
        const char *n = a["name"] | "";
        if (!*n) continue;
        if (np.artist[0]) strlcat(np.artist, ", ", sizeof(np.artist));
        strlcat(np.artist, n, sizeof(np.artist));
      }
    }
    if (!np.artist[0]) {
      strlcpy(np.artist, item["show"]["name"] | "", sizeof(np.artist));
    }

    strlcpy(np.album, item["album"]["name"] | "", sizeof(np.album));

    JsonArrayConst images = item["album"]["images"];
    if (images.isNull()) images = item["images"];   // episode artwork
    const char *art = images.isNull() ? nullptr : pickImage(images, 640);
    strlcpy(np.artUrl, art ? art : "", sizeof(np.artUrl));

    // The small cover too, for showing something quickly. Left empty when it is
    // the same URL as the big one (Spotify sent only one size).
    const char *small = images.isNull() ? nullptr : pickImage(images, 300);
    if (small && art && strcmp(small, art) != 0) {
      strlcpy(np.artUrlSmall, small, sizeof(np.artUrlSmall));
    } else {
      np.artUrlSmall[0] = 0;
    }
  }

  if (newTrack)                           return POLL_NEW_TRACK;
  if (seeked || wasPlaying != np.playing) return POLL_NEW_STATE;
  return POLL_SAME;
}

uint32_t spotifyProgressNow(const NowPlaying &np) {
  if (!np.loaded) return 0;
  uint32_t p = np.progressMs;
  if (np.playing) p += millis() - np.syncedAt;    // dead reckoning between polls
  return p > np.durationMs ? np.durationMs : p;
}

// Kept-alive connection to the album art server (i.scdn.co), like apiClient.
static WiFiClientSecure imgClient;
static HTTPClient       imgHttp;
static bool             imgReady = false;

static void imgReset() {
  imgHttp.end();
  imgClient.stop();
  imgReady = false;
}

bool spotifyWarmArtConn(const char *url) {
  if (!url || !*url) return false;

  // Already open: nothing to do.
  if (imgReady && imgClient.connected()) {
    return true;
  }

  // Host from the URL (between "//" and the next "/"). Taken from the URL
  // rather than hardcoded, because HTTPClient reuses an open socket without
  // checking its host.
  const char *p = strstr(url, "//");
  if (!p) return false;
  p += 2;
  const char *slash = strchr(p, '/');
  const size_t n = slash ? (size_t)(slash - p) : strlen(p);
  if (!n || n >= 128) return false;
  char host[128];
  memcpy(host, p, n);
  host[n] = 0;

  if (!imgReady) {
    secureClient(imgClient);
    imgHttp.setReuse(true);
    imgReady = true;
  }

  const uint32_t t0 = millis();
  const bool ok = imgClient.connect(host, 443);
  Serial.printf("[spotify] artwork connection warmed in %u ms (%s)\n",
                (unsigned)(millis() - t0), ok ? "ok" : "FAILED");
  if (!ok) imgReset();
  return ok;
}

uint8_t *spotifyFetchImage(const char *url, size_t *outLen) {
  *outLen = 0;
  if (!url || !*url) return nullptr;

  const uint32_t tConnect = millis();
  if (!imgReady) {
    secureClient(imgClient);
    imgHttp.setReuse(true);
    imgReady = true;
  }

  imgHttp.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!imgHttp.begin(imgClient, url)) { imgReset(); return nullptr; }

  int code = imgHttp.GET();
  if (code <= 0) {
    // The server closed the kept-alive socket. Retry once on a fresh one.
    imgReset();
    secureClient(imgClient);
    imgHttp.setReuse(true);
    imgReady = true;
    imgHttp.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    if (!imgHttp.begin(imgClient, url)) { imgReset(); return nullptr; }
    code = imgHttp.GET();
  }
  if (code != 200) {
    Serial.printf("[spotify] artwork HTTP %d\n", code);
    imgHttp.end();
    if (code <= 0) imgReset();
    return nullptr;
  }
  const uint32_t msConnect = millis() - tConnect;

  int len = imgHttp.getSize();
  // Spotify's 640px covers are up to about 313 KB; refuse anything over 400 KB.
  if (len <= 0 || len > 400 * 1024) {
    Serial.printf("[spotify] artwork has implausible length %d\n", len);
    imgHttp.end();
    return nullptr;
  }

  uint8_t *buf = (uint8_t *)ps_malloc(len);
  if (!buf) { imgHttp.end(); return nullptr; }

  // readBytes blocks until the data arrives or times out, so the transfer runs
  // at network speed.
  const uint32_t tRead = millis();
  WiFiClient *stream = imgHttp.getStreamPtr();
  stream->setTimeout(5000);

  int got = 0;
  while (got < len) {
    const int n = stream->readBytes(buf + got, len - got);
    if (n <= 0) break;                      // timed out or the peer went away
    got += n;
  }
  const uint32_t msRead = millis() - tRead;
  imgHttp.end();

  (void)msConnect; (void)msRead;

  if (got != len) {
    Serial.printf("[spotify] artwork truncated: %d of %d bytes\n", got, len);
    free(buf);
    return nullptr;
  }

  *outLen = len;
  return buf;
}
