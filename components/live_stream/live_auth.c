#include "live_auth.h"

#include <string.h>

bool live_auth_equal(const char *a, const char *b)
{
    if (!a || !b) {
        return false;
    }
    const size_t la = strlen(a);
    const size_t lb = strlen(b);
    /* Always walk the full fixed length; the checks above and below fold into one flag at the end. */
    unsigned diff = 0;
    for (size_t i = 0; i < LIVE_AUTH_MAX_LEN; i++) {
        const unsigned char ca = i < la ? (unsigned char)a[i] : 0;
        const unsigned char cb = i < lb ? (unsigned char)b[i] : 0;
        diff |= (unsigned)(ca ^ cb);
    }
    return diff == 0 && la == lb && la <= LIVE_AUTH_MAX_LEN;
}

void live_auth_token_to_hex(const uint8_t raw[LIVE_AUTH_TOKEN_BYTES], char *out)
{
    static const char HEX[] = "0123456789abcdef";
    for (size_t i = 0; i < LIVE_AUTH_TOKEN_BYTES; i++) {
        out[2 * i] = HEX[raw[i] >> 4];
        out[2 * i + 1] = HEX[raw[i] & 0x0F];
    }
    out[LIVE_AUTH_TOKEN_HEX] = '\0';
}

bool live_auth_cookie_get(const char *cookie_header, const char *name, char *out, size_t out_size)
{
    if (!cookie_header || !name || !out || out_size == 0 || name[0] == '\0') {
        return false;
    }
    const size_t name_len = strlen(name);
    const char *p = cookie_header;
    while (*p) {
        while (*p == ' ' || *p == ';') {
            p++;
        }
        const char *end = strchr(p, ';');
        if (!end) {
            end = p + strlen(p);
        }
        if ((size_t)(end - p) > name_len && strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
            const char *value = p + name_len + 1;
            const size_t value_len = (size_t)(end - value);
            if (value_len >= out_size) {
                return false;
            }
            memcpy(out, value, value_len);
            out[value_len] = '\0';
            return true;
        }
        p = end;
    }
    return false;
}
