/* Host test for the OTA signature verification logic (accept / reject / reject).
 *
 * On-device the verifier is nest_ota_verify_signature() which uses mbedtls
 * (ECDSA P-256 over the raw 32-byte SHA-256, MBEDTLS_MD_SHA256). That exact
 * algorithm is what this test exercises against the SAME embedded public key
 * (main/nest_ota_pubkey.h) using OpenSSL's libcrypto - the two implement
 * identical ECDSA P-256 / SHA-256 verification, so a pass here proves the key
 * material, the signing scheme and the accept/reject decisions are mutually
 * consistent end-to-end.
 *
 * It is NOT part of scripts/run_host_tests.sh (that harness uses a bare `cc`
 * with no OpenSSL), so build + run it explicitly from the repo root:
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_ota_signature.c -o /tmp/test_ota_sig \
 *      $(pkg-config --cflags --libs libcrypto) \
 *      && /tmp/test_ota_sig scripts/ota_signing_key.pem
 *
 * The single argument is the ECDSA P-256 private key PEM used to sign (must
 * match the embedded public key). Defaults to scripts/ota_signing_key.pem.
 *
 * Cases: (A) correct signature over the real hash  -> accept
 *        (B) signature over a tampered hash         -> reject
 *        (C) signature from a DIFFERENT key         -> reject */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/err.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/objects.h>

#include "nest_ota_pubkey.h"

/* ECDSA_do_sign / ECDSA_verify (sign/verify a precomputed digest directly, no
 * re-hash) are marked deprecated in OpenSSL 3.0 in favour of EVP_PKEY_sign, but
 * EVP re-hashes the message and cannot sign a raw 32-byte digest - which is
 * exactly what mbedtls_pk_verify() expects. So we intentionally use the
 * low-level API and silence the deprecation here (this is a host-only test, not
 * shipping firmware). */
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

static int g_failures = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("  FAIL: %s\n", msg);                                       \
            g_failures++;                                                      \
        } else {                                                               \
            printf("  ok:   %s\n", msg);                                        \
        }                                                                      \
    } while (0)

/* Sign a precomputed 32-byte digest with the private key, producing a DER
 * ECDSA-Sig-Value - exactly what mbedtls_pk_verify() consumes (ECDSA over the
 * raw 32-byte digest, no extra hashing). Returns 0 on success. */
static int sign_raw(EVP_PKEY *priv, const uint8_t *digest, uint8_t *sig, size_t *siglen)
{
    EC_KEY *ec = EVP_PKEY_get1_EC_KEY(priv);
    if (!ec) {
        return -1;
    }
    ECDSA_SIG *s = ECDSA_do_sign(digest, 32, ec);
    EC_KEY_free(ec);
    if (!s) {
        return -1;
    }
    int len = i2d_ECDSA_SIG(s, NULL);
    if (len < 0 || (size_t)len > *siglen) {
        ECDSA_SIG_free(s);
        return -1;
    }
    uint8_t *p = sig;
    len = i2d_ECDSA_SIG(s, &p);
    ECDSA_SIG_free(s);
    if (len < 0) {
        return -1;
    }
    *siglen = (size_t)len;
    return 0;
}

/* Verify a DER ECDSA signature over a 32-byte digest with the given public key.
 * Returns 1 = valid, 0 = invalid, <0 = error. Matches mbedtls_pk_verify() with
 * MBEDTLS_MD_SHA256 semantics (the 32 bytes are the digest, not re-hashed). */
static int verify_raw(EVP_PKEY *pub, const uint8_t *digest,
                      const uint8_t *sig, size_t siglen)
{
    EC_KEY *ec = EVP_PKEY_get1_EC_KEY(pub);
    if (!ec) {
        return -2;
    }
    int r = ECDSA_verify(0, digest, 32, sig, (int)siglen, ec);
    EC_KEY_free(ec);
    return r; /* 1 valid, 0 invalid, -1 error */
}

int main(int argc, char **argv)
{
    printf("[test_nest_ota_signature] ECDSA P-256 SHA-256 verify\n");

    const char *key_path = (argc > 1) ? argv[1] : "scripts/ota_signing_key.pem";

    OPENSSL_init_crypto(OPENSSL_INIT_LOAD_CRYPTO_STRINGS, NULL);

    /* Load the private key used to sign. */
    FILE *fk = fopen(key_path, "rb");
    if (!fk) {
        fprintf(stderr, "cannot open private key: %s\n", key_path);
        return 2;
    }
    EVP_PKEY *priv = PEM_read_PrivateKey(fk, NULL, NULL, NULL);
    fclose(fk);
    if (!priv) {
        fprintf(stderr, "cannot parse private key\n");
        return 2;
    }

    /* Load the embedded public key (same header the firmware compiles in). */
    BIO *bio = BIO_new_mem_buf(kOtaPubKeyPem, (int)sizeof(kOtaPubKeyPem));
    EVP_PKEY *pub = PEM_read_bio_PUBKEY(bio, NULL, NULL, NULL);
    BIO_free(bio);
    if (!pub) {
        fprintf(stderr, "cannot parse embedded public key\n");
        ERR_print_errors_fp(stderr);
        return 2;
    }

    /* Real hash + a tampered one. */
    uint8_t real_hash[32];
    uint8_t bad_hash[32];
    for (int i = 0; i < 32; i++) {
        real_hash[i] = (uint8_t)(i * 7 + 3);
        bad_hash[i] = (uint8_t)(i * 7 + 3);
    }
    bad_hash[0] ^= 0xFF; /* flip one byte */

    uint8_t sig[256];
    size_t siglen = sizeof(sig);
    if (sign_raw(priv, real_hash, sig, &siglen) != 0) {
        fprintf(stderr, "signing failed\n");
        return 2;
    }

    /* (A) correct signature over the real hash -> accept (== 1). */
    int a = verify_raw(pub, real_hash, sig, siglen);
    CHECK(a == 1, "(A) correct signature accepted");

    /* (B) same signature, tampered hash -> reject (== 0). */
    int b = verify_raw(pub, bad_hash, sig, siglen);
    CHECK(b == 0, "(B) tampered hash rejected");

    /* (C) signature made with a DIFFERENT key -> reject (== 0). */
    EVP_PKEY *other = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256");
    int c = -1;
    if (other) {
        uint8_t sig2[256];
        size_t sig2len = sizeof(sig2);
        if (sign_raw(other, real_hash, sig2, &sig2len) == 0) {
            c = verify_raw(pub, real_hash, sig2, sig2len);
        }
        EVP_PKEY_free(other);
    }
    CHECK(c == 0, "(C) different-key signature rejected");

    EVP_PKEY_free(priv);
    EVP_PKEY_free(pub);

    if (g_failures == 0) {
        printf("ALL SIGNATURE TESTS PASSED\n");
        return 0;
    }
    printf("%d SIGNATURE TEST(S) FAILED\n", g_failures);
    return 1;
}
