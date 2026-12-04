# Host-side unit tests for the portable OTP core (needs gcc and OpenSSL headers).
CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -g

otp_core_test: otp_core_test.c otp_hmac_host.c ../../main/otp/otp_core.c ../../main/otp/otp_core.h ../../main/otp/otp_sha1.c ../../main/otp/otp_sha1.h
	$(CC) $(CFLAGS) -o $@ otp_core_test.c otp_hmac_host.c ../../main/otp/otp_core.c ../../main/otp/otp_sha1.c -lcrypto

.PHONY: test clean
test: otp_core_test
	./otp_core_test

clean:
	rm -f otp_core_test
