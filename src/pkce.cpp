#include "pkce.h"

#include <esp_system.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>

#include <string.h>

size_t base64url(const uint8_t *in, size_t inLen, char *out, size_t outSize) {
  if (!out || outSize == 0) return 0;
  out[0] = 0;

  // Encode into scratch, because mbedtls adds padding and a NUL that may not
  // fit the caller's buffer.
  uint8_t scratch[128];
  if (((inLen + 2) / 3) * 4 + 1 > sizeof(scratch)) return 0;

  size_t n = 0;
  if (mbedtls_base64_encode(scratch, sizeof(scratch), &n, in, inLen) != 0) {
    return 0;
  }

  // base64url swaps '+' for '-' and '/' for '_', and drops the '=' padding.
  while (n > 0 && scratch[n - 1] == '=') n--;
  if (n + 1 > outSize) return 0;

  for (size_t i = 0; i < n; i++) {
    char c = (char)scratch[i];
    if (c == '+')      c = '-';
    else if (c == '/') c = '_';
    out[i] = c;
  }
  out[n] = 0;

  return n;
}

bool pkceState(char *out, size_t outSize) {
  uint8_t raw[16];                 // 128 bits -> 22 base64url characters
  esp_fill_random(raw, sizeof(raw));
  return base64url(raw, sizeof(raw), out, outSize) == 22;
}

bool pkcePair(char *verifier, size_t vSize, char *challenge, size_t cSize) {
  // RFC 7636 allows 43 to 128 characters. 32 random bytes encode to exactly
  // 43, which is the shortest legal verifier and still a full 256 bits.
  uint8_t raw[32];
  esp_fill_random(raw, sizeof(raw));
  if (base64url(raw, sizeof(raw), verifier, vSize) != 43) return false;

  // The challenge is the SHA-256 of the verifier's text, not of the raw bytes.
  uint8_t digest[32];
#if MBEDTLS_VERSION_MAJOR >= 3
  // mbedtls 3 dropped the _ret suffix and made the plain name return int.
  if (mbedtls_sha256((const unsigned char *)verifier, 43, digest, 0) != 0) return false;
#else
  // mbedtls 2 (ESP-IDF 4.4, Arduino core 2.0.17) needs the _ret version.
  if (mbedtls_sha256_ret((const unsigned char *)verifier, 43, digest, 0) != 0) return false;
#endif

  return base64url(digest, sizeof(digest), challenge, cSize) == 43;
}
