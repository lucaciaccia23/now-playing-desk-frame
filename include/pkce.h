#pragma once
#include <Arduino.h>

// PKCE (RFC 7636), so the frame can sign in to Spotify without a client
// secret. The frame keeps a random verifier and sends only its hash, so a
// stolen authorisation code is useless without the verifier.

// base64url without padding. Returns the length, or 0 if out is too small.
size_t base64url(const uint8_t *in, size_t inLen, char *out, size_t outSize);

// 128 random bits as 22 base64url characters: the OAuth state. The relay
// files the code under it, so it must be unguessable. Needs 23 bytes.
bool pkceState(char *out, size_t outSize);

// A verifier (256 bits, 43 characters) and its S256 challenge (43 characters).
// Both buffers need at least 44 bytes.
bool pkcePair(char *verifier, size_t vSize, char *challenge, size_t cSize);
