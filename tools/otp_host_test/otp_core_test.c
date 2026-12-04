/* Host tests for main/otp/otp_core.c. Build and run with: make -C tools/otp_host_test */
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdlib.h>
#include "../../main/otp/otp_core.h"
#include "../../main/otp/otp_sha1.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static void test_sha1_vs_openssl(void)
{
    /* otp_hmac_sha1 against OpenSSL for many key/message lengths, including
     * keys longer than the 64 byte block and messages crossing block edges. */
    srand(12345);
    uint8_t key[200], msg[300];
    for (int iter = 0; iter < 2000; iter++) {
        size_t kl = (size_t) (rand() % 150);
        size_t ml = (size_t) (rand() % 260);
        for (size_t i = 0; i < kl; i++) { key[i] = (uint8_t) rand(); }
        for (size_t i = 0; i < ml; i++) { msg[i] = (uint8_t) rand(); }
        uint8_t a[20], b[EVP_MAX_MD_SIZE];
        unsigned int bl = 0;
        otp_hmac_sha1(key, kl, msg, ml, a);
        HMAC(EVP_sha1(), kl ? key : (const uint8_t *) "", (int) kl, ml ? msg : (const uint8_t *) "", ml, b, &bl);
        CHECK(bl == 20 && memcmp(a, b, 20) == 0);
    }
    /* RFC 2202 test case 2 */
    uint8_t out[20];
    otp_hmac_sha1((const uint8_t *) "Jefe", 4, (const uint8_t *) "what do ya want for nothing?", 28, out);
    const uint8_t exp[20] = {0xef,0xfc,0xdf,0x6a,0xe5,0xeb,0x2f,0xa2,0xd2,0x74,0x16,0xd5,0xf1,0x84,0xdf,0x9c,0x25,0x9a,0x7c,0x79};
    CHECK(memcmp(out, exp, 20) == 0);
}

static void test_base32(void)
{
    /* RFC 4648 vectors (padding omitted) */
    struct { const char *in; const char *out; } v[] = {
        {"", ""}, {"f", "MY"}, {"fo", "MZXQ"}, {"foo", "MZXW6"},
        {"foob", "MZXW6YQ"}, {"fooba", "MZXW6YTB"}, {"foobar", "MZXW6YTBOI"},
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        char enc[32];
        size_t n = strlen(v[i].in);
        if (n == 0) { continue; }
        CHECK(otp_base32_encode((const uint8_t *) v[i].in, n, enc, sizeof(enc)) == strlen(v[i].out));
        CHECK(strcmp(enc, v[i].out) == 0);
        uint8_t dec[32];
        CHECK(otp_base32_decode(enc, strlen(enc), dec, sizeof(dec)) == n);
        CHECK(memcmp(dec, v[i].in, n) == 0);
    }
    uint8_t d[8];
    CHECK(otp_base32_decode("MZXW6!", 6, d, sizeof(d)) == 0);   /* invalid char */
    CHECK(otp_base32_decode("mzxw6", 5, d, sizeof(d)) == 0);    /* strict upper case */
    CHECK(otp_base32_decode("MZXW6YTBOI", 10, d, 3) == 0);      /* overflow */
    CHECK(otp_base32_decode("MZ", 2, d, sizeof(d)) == 0);        /* non-canonical trailing bits */
    char small[4];
    CHECK(otp_base32_encode((const uint8_t *) "foobar", 6, small, sizeof(small)) == 0);

    /* 20 byte secret -> 32 chars, 32 byte key -> 52 chars */
    uint8_t k20[20] = {0}, k32[32] = {0};
    char e32[64];
    CHECK(otp_base32_encode(k20, 20, e32, sizeof(e32)) == OTP_SECRET_B32_LEN);
    CHECK(otp_base32_encode(k32, 32, e32, sizeof(e32)) == OTP_SESSION_KEY_B32_LEN);
}

static void test_hotp_rfc4226(void)
{
    /* RFC 4226 appendix D, secret "12345678901234567890" */
    const uint8_t key[] = "12345678901234567890";
    const uint32_t expect[10] = {755224, 287082, 359152, 969429, 338314,
                                 254676, 287922, 162583, 399871, 520489};
    for (int i = 0; i < 10; i++) {
        uint32_t v;
        CHECK(otp_hotp(key, 20, (uint64_t) i, 6, &v));
        CHECK(v == expect[i]);
    }
}

static void test_totp_rfc6238(void)
{
    /* RFC 6238 appendix B (SHA1), last 6 of the 8 digit values */
    const uint8_t key[] = "12345678901234567890";
    struct { int64_t t; const char *code; } v[] = {
        {59, "287082"}, {1111111109, "081804"}, {1111111111, "050471"},
        {1234567890, "005924"}, {2000000000, "279037"}, {20000000000LL, "353130"},
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        int64_t last = 0;
        CHECK(otp_totp_check(key, 20, v[i].t, v[i].code, &last));
        CHECK(last == v[i].t / 30);
    }
}

static void test_totp_window_and_replay(void)
{
    const uint8_t key[] = "12345678901234567890";
    int64_t last = 0;

    /* code for T=1111111109 is step 37037036; accepted one step early and late */
    CHECK(otp_totp_check(key, 20, 1111111109 - 30, "081804", &last));
    CHECK(last == 37037036);

    /* replay of the same code, at any time inside the window, is rejected */
    CHECK(!otp_totp_check(key, 20, 1111111109 - 30, "081804", &last));
    CHECK(!otp_totp_check(key, 20, 1111111109, "081804", &last));
    CHECK(!otp_totp_check(key, 20, 1111111109 + 30, "081804", &last));
    CHECK(last == 37037036);

    /* an older step than the last accepted one is rejected */
    last = 37037037;
    CHECK(!otp_totp_check(key, 20, 1111111109, "081804", &last));

    /* outside the +/-1 window */
    last = 0;
    CHECK(!otp_totp_check(key, 20, 1111111109 + 90, "081804", &last));
    CHECK(last == 0);

    /* formatting: spaces ok, anything else rejected */
    last = 0;
    CHECK(otp_totp_check(key, 20, 1111111109, "081 804", &last));
    last = 0;
    CHECK(!otp_totp_check(key, 20, 1111111109, "08180", &last));
    CHECK(!otp_totp_check(key, 20, 1111111109, "0818044", &last));
    CHECK(!otp_totp_check(key, 20, 1111111109, "08180a", &last));
    CHECK(!otp_totp_check(key, 20, 1111111109, "", &last));
    CHECK(!otp_totp_check(key, 20, 1111111109, NULL, &last));
}

static void test_tokens(void)
{
    uint8_t key[OTP_SESSION_KEY_BYTES];
    for (int i = 0; i < OTP_SESSION_KEY_BYTES; i++) { key[i] = (uint8_t) (i * 7 + 1); }
    char tok[OTP_TOKEN_MAX_LEN];
    int64_t now = 1800000000;

    CHECK(otp_token_mint(key, 0xDEADBEEF, now, OTP_SESSION_TTL_SEC, tok, sizeof(tok)));
    CHECK(strlen(tok) == 73);
    CHECK(otp_token_verify(key, 0xDEADBEEF, now, tok));
    CHECK(otp_token_verify(key, 0xDEADBEEF, now + OTP_SESSION_TTL_SEC - 1, tok));

    /* expired, wrong boot id, wrong key */
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now + OTP_SESSION_TTL_SEC, tok));
    CHECK(!otp_token_verify(key, 0xDEADBEEE, now, tok));
    uint8_t key2[OTP_SESSION_KEY_BYTES];
    memcpy(key2, key, sizeof(key)); key2[0] ^= 1;
    CHECK(!otp_token_verify(key2, 0xDEADBEEF, now, tok));

    /* issued in the future beyond skew */
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now - 400, tok));
    CHECK(otp_token_verify(key, 0xDEADBEEF, now - 200, tok));

    /* tampering with any single character must fail */
    for (size_t i = 0; i < strlen(tok); i++) {
        char bad[OTP_TOKEN_MAX_LEN];
        strcpy(bad, tok);
        if (bad[i] == '.') { continue; }
        bad[i] = (bad[i] == 'A') ? 'B' : 'A';
        CHECK(!otp_token_verify(key, 0xDEADBEEF, now, bad));
    }

    /* malformed input */
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now, ""));
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now, NULL));
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now, "."));
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now, "AAAA.BBBB"));
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now, "no-dot-here"));
    char longtok[200];
    memset(longtok, 'A', sizeof(longtok) - 1); longtok[sizeof(longtok) - 1] = 0;
    CHECK(!otp_token_verify(key, 0xDEADBEEF, now, longtok));
    CHECK(!otp_token_mint(key, 1, now, 0, tok, sizeof(tok)));
    CHECK(!otp_token_mint(key, 1, now, 60, tok, 10));
}

static void test_uri(void)
{
    char uri[200];
    CHECK(otp_build_uri("Bitaxe", "bitaxe gamma", "JBSWY3DPEHPK3PXP", uri, sizeof(uri)));
    CHECK(strcmp(uri, "otpauth://totp/Bitaxe:bitaxe%20gamma?secret=JBSWY3DPEHPK3PXP&issuer=Bitaxe") == 0);
    CHECK(!otp_build_uri("Bitaxe", "x", "JBSWY3DPEHPK3PXP", uri, 20));
}

int main(void)
{
    test_sha1_vs_openssl();
    test_base32();
    test_hotp_rfc4226();
    test_totp_rfc6238();
    test_totp_window_and_replay();
    test_tokens();
    test_uri();
    if (failures) { printf("%d check(s) FAILED\n", failures); return 1; }
    printf("all otp_core tests passed\n");
    return 0;
}
