#pragma once

/* Embedded ECDSA P-256 public key for OTA image signature verification.
 *
 * PRODUCTION KEY - swapped in 2026-10-25 (D2 stage-2). The test keypair
 * (`scripts/ota_signing_key.pem`) is no longer accepted by any unit built from
 * this tree.
 *
 * Matches `scripts/ota_release_key.pem`, the only key allowed to sign release
 * images:
 *     python3 scripts/release_nest_ota.py build/papillon_nest.bin \
 *         --version 1.0.1 --key scripts/ota_release_key.pem
 * On-device we verify the ECDSA signature over the image SHA-256 with this key
 * before committing the OTA partition (nest_ota.c:nest_ota_verify_signature).
 *
 * Two consequences worth spelling out, because both are unrecoverable if missed:
 *
 *  1. Changing this literal changes the firmware binary. Every image must
 *     therefore be RE-SIGNED AFTER the swap - a manifest produced before it
 *     fails to verify even though it was signed with the matching private key
 *     (the digest no longer describes the binary that gets built).
 *  2. The private key must never leave the release machine: not in the cloud
 *     function, not in cloud storage, not in this repo. Losing it means every
 *     shipped unit is permanently unable to verify any future image.
 *
 * Until Secure Boot (M4) is fused, this software verify is the only thing
 * standing between a hallway attacker and RCE. */

static const char kOtaPubKeyPem[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEaO+x0rNj2jONZQR4nuGPAwM42qRW\n"
    "oEAS5NNpxDfMryiS4QFN9aDKySCUyexB2PwLZjP23WoOySrjMfO8uMrSUA==\n"
    "-----END PUBLIC KEY-----\n";
