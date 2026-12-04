# OTP login (TOTP)

Optional two-factor login for the web UI and REST API. Off by default.

## What it protects

When OTP is enabled, every state-changing API call needs either a session token
(`X-OTP-Session` header) or a fresh TOTP code (`X-TOTP` header):

`PATCH /api/system`, `POST /api/system/restart`, `POST /api/system/boot`,
`POST /api/system/pause`, `POST /api/system/resume`, `PUT|DELETE /api/system/pools/*`,
`POST /api/system/OTA`, `POST /api/system/OTAWWW`, `POST /api/theme`.

Read-only calls (`GET /api/system/info`, statistics, logs, websockets) stay open.

## Endpoints

| Call | Purpose |
|---|---|
| `GET /api/otp/status` | `{enabled, clockSynced}` |
| `POST /api/otp/enroll` | New pending secret + `otpauth://` URI (only while OTP is off; nothing stored yet) |
| `PATCH /api/otp` `{enabled}` + `X-TOTP` | `true`: confirm enrollment with a code from the new secret. `false`: turn off (needs a current code) |
| `POST /api/otp/session` + `X-TOTP` | Exchange a code for a 24 h session token |

## Design

- TOTP: RFC 6238, HMAC-SHA1, 6 digits, 30 s, window of +/-1 step. A step can be used once
  (monotonic `last_step`, persisted), so a sniffed code cannot be replayed.
- Session token: `base32(iat|exp|boot_id) "." base32(HMAC-SHA256(session_key, ...))`,
  constant-time compare. The session key and `boot_id` are random per enrollment, so
  re-enrolling or disabling invalidates every session. Reboots do not.
- Rate limit: 5 wrong credentials within 60 s block attempts for 5 minutes (RAM only).
  Requests with no credential at all do not count.
- Secret, session key and counter live in NVS keys that have no `rest_name`, so they are never
  readable or writable through `PATCH /api/system`. NVS is not encrypted.
- HMAC-SHA1 is a small built-in implementation (`otp_sha1.c`, tested against OpenSSL); HMAC-SHA256
  uses PSA like the Stratum V2 code.

## Things to know

- **Clock.** TOTP needs the right time. SNTP (`pool.ntp.org`) is started when OTP is on; the pool's
  `ntime` also sets the clock. Until the clock is set, protected calls answer `503`.
- **AP setup mode is exempt.** The clock cannot be synced there and the owner must be able to fix WiFi.
- **Plain HTTP.** The enrollment secret crosses the LAN unencrypted once. Enrol on a network you trust.
- **Enrollment is open while OTP is off.** That is no worse than the miner without OTP.
- **Lost authenticator.** Disabling needs a code, so keep a copy of the secret. If it is gone, re-flash
  the factory image, which rewrites the NVS config and clears OTP.

## Tests

`make -C tools/otp_host_test test` runs the portable core (`otp_core.c`, `otp_sha1.c`) on a host against
the RFC 4226 and RFC 6238 vectors, replay/window cases, token tampering and base32 edge cases.
Needs `gcc` and OpenSSL headers. The web UI side is covered by `otp.interceptor.spec.ts`.
