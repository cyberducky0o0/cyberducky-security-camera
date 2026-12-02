/* Host-side tests for live_auth.c. Run from the project root:
 *   cc -Wall -Wextra -Werror -Icomponents/live_stream components/live_stream/live_auth.c \
 *      components/live_stream/test_host/live_auth_test.c -o /tmp/live_auth_test && /tmp/live_auth_test
 */
#include <stdio.h>
#include <string.h>

#include "live_auth.h"

static int s_failed;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            printf("FAIL line %d: %s\n", __LINE__, #cond);             \
            s_failed++;                                                \
        }                                                              \
    } while (0)

static void test_equal(void)
{
    CHECK(live_auth_equal("secret-key", "secret-key"));
    CHECK(!live_auth_equal("secret-key", "secret-kez"));
    CHECK(!live_auth_equal("secret-key", "secret-ke"));  /* prefix of the real key */
    CHECK(!live_auth_equal("secret-ke", "secret-key"));
    CHECK(!live_auth_equal("", "secret-key"));
    CHECK(live_auth_equal("", ""));
    CHECK(!live_auth_equal(NULL, "x"));
    CHECK(!live_auth_equal("x", NULL));

    /* Strings longer than the limit never match, even against themselves. */
    char big[LIVE_AUTH_MAX_LEN + 8];
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    CHECK(!live_auth_equal(big, big));
    /* Same first 64 characters, different length. */
    big[LIVE_AUTH_MAX_LEN + 2] = '\0';
    char big2[LIVE_AUTH_MAX_LEN + 8];
    memset(big2, 'a', sizeof(big2) - 1);
    big2[sizeof(big2) - 1] = '\0';
    CHECK(!live_auth_equal(big, big2));
}

static void test_hex(void)
{
    uint8_t raw[LIVE_AUTH_TOKEN_BYTES];
    for (size_t i = 0; i < sizeof(raw); i++) {
        raw[i] = (uint8_t)(i * 17);
    }
    char out[LIVE_AUTH_TOKEN_HEX + 1];
    live_auth_token_to_hex(raw, out);
    CHECK(strcmp(out, "00112233445566778899aabbccddeeff") == 0);
}

static void test_cookie(void)
{
    char v[40];
    CHECK(live_auth_cookie_get("sid=abc123", "sid", v, sizeof(v)) && strcmp(v, "abc123") == 0);
    CHECK(live_auth_cookie_get("a=1; sid=abc123; b=2", "sid", v, sizeof(v)) && strcmp(v, "abc123") == 0);
    CHECK(live_auth_cookie_get("a=1;sid=abc123", "sid", v, sizeof(v)) && strcmp(v, "abc123") == 0);
    CHECK(live_auth_cookie_get("sid=", "sid", v, sizeof(v)) && strcmp(v, "") == 0);
    CHECK(!live_auth_cookie_get("xsid=abc", "sid", v, sizeof(v)));      /* name must match exactly */
    CHECK(!live_auth_cookie_get("sidx=abc", "sid", v, sizeof(v)));
    CHECK(!live_auth_cookie_get("a=1; b=2", "sid", v, sizeof(v)));
    CHECK(!live_auth_cookie_get("", "sid", v, sizeof(v)));
    CHECK(!live_auth_cookie_get(NULL, "sid", v, sizeof(v)));
    char tiny[4];
    CHECK(!live_auth_cookie_get("sid=abcdef", "sid", tiny, sizeof(tiny)));   /* does not fit */
    CHECK(live_auth_cookie_get("sid=abc", "sid", tiny, sizeof(tiny)) && strcmp(tiny, "abc") == 0);
}

int main(void)
{
    test_equal();
    test_hex();
    test_cookie();
    if (s_failed) {
        printf("%d check(s) failed\n", s_failed);
        return 1;
    }
    printf("all live_auth checks passed\n");
    return 0;
}
