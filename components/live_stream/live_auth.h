#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Pure helpers for the live view login. No ESP-IDF calls, so they are unit-tested on the host
 * (components/live_stream/test_host/). */

#define LIVE_AUTH_TOKEN_BYTES 16
#define LIVE_AUTH_TOKEN_HEX   (LIVE_AUTH_TOKEN_BYTES * 2)
/* Longest string live_auth_equal will accept; anything longer never matches. */
#define LIVE_AUTH_MAX_LEN     64

/* Compares two secrets without stopping at the first difference, so response time does not reveal how many
 * leading characters were right. Either argument may be NULL (never equal). */
bool live_auth_equal(const char *a, const char *b);

/* Writes raw as lowercase hex plus a terminating NUL; out must hold LIVE_AUTH_TOKEN_HEX + 1 bytes. */
void live_auth_token_to_hex(const uint8_t raw[LIVE_AUTH_TOKEN_BYTES], char *out);

/*
 * Finds the cookie called name in a Cookie header ("a=1; sid=abc; b=2") and copies its value to out.
 * Returns false if it is absent or does not fit in out_size.
 */
bool live_auth_cookie_get(const char *cookie_header, const char *name, char *out, size_t out_size);
