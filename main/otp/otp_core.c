#include "otp_core.h"

#include <stdio.h>
#include <string.h>

static const char B32_ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

size_t otp_base32_encode(const uint8_t *in, size_t len, char *out, size_t out_cap)
{
    size_t needed = (len * 8 + 4) / 5;
    if (out_cap < needed + 1) {
        return 0;
    }

    size_t o = 0;
    uint32_t buf = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        buf = (buf << 8) | in[i];
        bits += 8;
        while (bits >= 5) {
            out[o++] = B32_ALPHABET[(buf >> (bits - 5)) & 0x1F];
            bits -= 5;
        }
        buf &= (1u << bits) - 1u;
    }
    if (bits > 0) {
        out[o++] = B32_ALPHABET[(buf << (5 - bits)) & 0x1F];
    }
    out[o] = '\0';
    return o;
}

size_t otp_base32_decode(const char *in, size_t in_len, uint8_t *out, size_t out_cap)
{
    uint32_t buf = 0;
    int bits = 0;
    size_t o = 0;

    for (size_t i = 0; i < in_len; i++) {
        char c = in[i];
        int v;
        if (c >= 'A' && c <= 'Z') {
            v = c - 'A';
        } else if (c >= '2' && c <= '7') {
            v = c - '2' + 26;
        } else {
            return 0;
        }
        buf = (buf << 5) | (uint32_t) v;
        bits += 5;
        if (bits >= 8) {
            if (o >= out_cap) {
                return 0;
            }
            out[o++] = (uint8_t) ((buf >> (bits - 8)) & 0xFF);
            bits -= 8;
            buf &= (1u << bits) - 1u;
        }
    }

    /* Canonical encodings only: leftover padding bits must be zero, otherwise
     * several different strings would decode to the same bytes. */
    if (bits > 0 && buf != 0) {
        return 0;
    }
    return o;
}

bool otp_hotp(const uint8_t *key, size_t key_len, uint64_t counter, int digits, uint32_t *out)
{
    if (digits < 1 || digits > 9) {
        return false;
    }

    uint8_t msg[8];
    for (int i = 7; i >= 0; i--) {
        msg[i] = (uint8_t) (counter & 0xFF);
        counter >>= 8;
    }

    uint8_t mac[20];
    if (!otp_hmac(OTP_HASH_SHA1, key, key_len, msg, sizeof(msg), mac)) {
        return false;
    }

    int off = mac[19] & 0x0F;
    uint32_t bin = ((uint32_t) (mac[off] & 0x7F) << 24) | ((uint32_t) mac[off + 1] << 16) |
                   ((uint32_t) mac[off + 2] << 8) | (uint32_t) mac[off + 3];

    uint32_t mod = 1;
    for (int i = 0; i < digits; i++) {
        mod *= 10;
    }
    *out = bin % mod;
    return true;
}

static bool parse_code6(const char *s, uint32_t *out)
{
    uint32_t v = 0;
    int cnt = 0;
    if (!s) {
        return false;
    }
    for (; *s; s++) {
        if (*s == ' ') {
            continue;
        }
        if (*s < '0' || *s > '9') {
            return false;
        }
        if (++cnt > 6) {
            return false;
        }
        v = v * 10u + (uint32_t) (*s - '0');
    }
    if (cnt != 6) {
        return false;
    }
    *out = v;
    return true;
}

bool otp_totp_check(const uint8_t *key, size_t key_len, int64_t now,
                    const char *code, int64_t *last_step)
{
    uint32_t user;
    if (!parse_code6(code, &user) || now < 0) {
        return false;
    }

    int64_t step = now / OTP_TOTP_PERIOD_SEC;
    bool ok = false;
    int64_t matched = 0;

    for (int off = -1; off <= 1; off++) {
        int64_t s = step + off;
        if (s < 0) {
            continue;
        }

        uint32_t c;
        if (!otp_hotp(key, key_len, (uint64_t) s, 6, &c)) {
            return false;
        }

        /* Replay protection: a step may only be used if it is newer than the
         * last accepted one. The code is still computed so the work done does
         * not depend on the replay state. */
        bool fresh = s > *last_step;
        if (fresh && ((c ^ user) == 0) && (!ok || s > matched)) {
            ok = true;
            matched = s;
        }
    }

    if (ok) {
        *last_step = matched;
    }
    return ok;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v);
    p[1] = (uint8_t) (v >> 8);
    p[2] = (uint8_t) (v >> 16);
    p[3] = (uint8_t) (v >> 24);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

bool otp_token_mint(const uint8_t key[OTP_SESSION_KEY_BYTES], uint32_t boot_id,
                    int64_t now, uint32_t ttl_sec, char *out, size_t out_cap)
{
    if (ttl_sec == 0 || now < 0 || out_cap < OTP_TOKEN_MAX_LEN) {
        return false;
    }

    uint8_t payload[OTP_TOKEN_PAYLOAD_BYTES];
    put_le32(payload + 0, (uint32_t) now);
    put_le32(payload + 4, (uint32_t) (now + ttl_sec));
    put_le32(payload + 8, boot_id);

    char payload_b32[24];
    size_t pl = otp_base32_encode(payload, sizeof(payload), payload_b32, sizeof(payload_b32));
    if (pl == 0) {
        return false;
    }

    uint8_t mac[32];
    if (!otp_hmac(OTP_HASH_SHA256, key, OTP_SESSION_KEY_BYTES, (const uint8_t *) payload_b32, pl, mac)) {
        return false;
    }

    char sig_b32[OTP_SESSION_KEY_B32_LEN + 1];
    size_t sl = otp_base32_encode(mac, sizeof(mac), sig_b32, sizeof(sig_b32));
    if (sl == 0) {
        return false;
    }

    memcpy(out, payload_b32, pl);
    out[pl] = '.';
    memcpy(out + pl + 1, sig_b32, sl);
    out[pl + 1 + sl] = '\0';
    return true;
}

bool otp_token_verify(const uint8_t key[OTP_SESSION_KEY_BYTES], uint32_t boot_id,
                      int64_t now, const char *token)
{
    if (!token || now < 0) {
        return false;
    }

    size_t tlen = 0;
    while (tlen <= OTP_TOKEN_MAX_LEN && token[tlen] != '\0') {
        tlen++;
    }
    if (tlen == 0 || tlen >= OTP_TOKEN_MAX_LEN) {
        return false;
    }

    const char *dot = memchr(token, '.', tlen);
    if (!dot) {
        return false;
    }
    size_t p_len = (size_t) (dot - token);
    size_t s_len = tlen - p_len - 1;
    if (p_len == 0 || s_len == 0) {
        return false;
    }

    uint8_t payload[16];
    if (otp_base32_decode(token, p_len, payload, sizeof(payload)) != OTP_TOKEN_PAYLOAD_BYTES) {
        return false;
    }

    uint8_t sig[40];
    if (otp_base32_decode(dot + 1, s_len, sig, sizeof(sig)) != 32) {
        return false;
    }

    uint8_t mac[32];
    if (!otp_hmac(OTP_HASH_SHA256, key, OTP_SESSION_KEY_BYTES, (const uint8_t *) token, p_len, mac)) {
        return false;
    }

    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) {
        diff |= (uint8_t) (mac[i] ^ sig[i]);
    }
    if (diff != 0) {
        return false;
    }

    int64_t iat = (int64_t) get_le32(payload + 0);
    int64_t exp = (int64_t) get_le32(payload + 4);
    uint32_t bid = get_le32(payload + 8);

    if (exp <= now) {
        return false;
    }
    if (iat > now + 300) {
        return false; /* issued in the future (allow 5 min skew) */
    }
    if (bid != boot_id) {
        return false;
    }
    return true;
}

static bool url_encode(const char *in, char *out, size_t out_cap, size_t *written)
{
    size_t o = 0;
    for (; *in; in++) {
        unsigned char c = (unsigned char) *in;
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                          c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            if (o + 1 >= out_cap) {
                return false;
            }
            out[o++] = (char) c;
        } else {
            if (o + 3 >= out_cap) {
                return false;
            }
            snprintf(out + o, out_cap - o, "%%%02X", c);
            o += 3;
        }
    }
    out[o] = '\0';
    *written = o;
    return true;
}

bool otp_build_uri(const char *issuer, const char *label, const char *secret_b32,
                   char *out, size_t out_cap)
{
    char iss[64];
    char lab[96];
    size_t n;
    if (!url_encode(issuer, iss, sizeof(iss), &n) || !url_encode(label, lab, sizeof(lab), &n)) {
        return false;
    }

    int len = snprintf(out, out_cap, "otpauth://totp/%s:%s?secret=%s&issuer=%s", iss, lab, secret_b32, iss);
    return len > 0 && (size_t) len < out_cap;
}
