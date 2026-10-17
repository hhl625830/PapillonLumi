#!/usr/bin/env python3
"""Sign a PAPILLON Nest OTA firmware image.

Computes the SHA-256 of the .bin, signs that 32-byte digest with the ECDSA
P-256 private key (DER signature), and prints a JSON manifest the phone /
release pipeline carries alongside the image:

    { "sha256": "<64 hex>", "sig": "<hex DER>", "version": "<string>",
      "total_size": <bytes>, "key": "TEST" }

The on-device verifier (nest_ota_verify_signature, mbedtls) checks `sig` against
`sha256` using the embedded public key (main/nest_ota_pubkey.h). The signature
MUST be a DER-encoded ECDSA-Sig-Value over the raw 32-byte SHA-256 digest -
which is exactly what both OpenSSL and Python `cryptography` emit for ECDSA.

*** TEST KEY WARNING ***: ota_signing_key.pem is a TEST keypair. Production
signing must use the release pipeline's key; see docs/PLAN/OTA_*.md (D2/M4).

Usage:
    python3 scripts/sign_ota.py <firmware.bin> [--version 1.0.1] [--key path.pem]
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DEFAULT_KEY = os.path.join(SCRIPT_DIR, "ota_signing_key.pem")


def sign_openssl(key_pem, data):
    """Sign raw `data` with the private key using OpenSSL (DER ECDSA over the
    precomputed 32-byte digest - digest applied by the caller)."""
    import tempfile
    with tempfile.NamedTemporaryFile(delete=False) as f:
        f.write(data)
        path = f.name
    sig_path = path + ".sig"
    try:
        subprocess.check_call(
            ["openssl", "dgst", "-sha256", "-sign", key_pem,
             "-out", sig_path, path],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with open(sig_path, "rb") as s:
            return s.read()
    finally:
        os.unlink(path)
        if os.path.exists(sig_path):
            os.unlink(sig_path)


def sign_cryptography(key_pem, data):
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.serialization import load_pem_private_key
    with open(key_pem, "rb") as k:
        priv = load_pem_private_key(k.read(), password=None)
    return priv.sign(data, ec.ECDSA(hashes.SHA256()))


def main():
    ap = argparse.ArgumentParser(description="Sign a Nest OTA firmware image")
    ap.add_argument("bin", help="path to the firmware .bin to sign")
    ap.add_argument("--version", default="1.0.0",
                    help="firmware version string (semver, max 31 chars)")
    ap.add_argument("--key", default=DEFAULT_KEY,
                    help="ECDSA P-256 private key PEM")
    ap.add_argument("--out", default=None,
                    help="write manifest JSON here (default: stdout)")
    args = ap.parse_args()

    if not os.path.exists(args.bin):
        sys.stderr.write("firmware not found: %s\n" % args.bin)
        return 2
    if not os.path.exists(args.key):
        sys.stderr.write("key not found: %s\n" % args.key)
        return 2
    if len(args.version) > 31:
        sys.stderr.write("--version exceeds 31 chars\n")
        return 2

    with open(args.bin, "rb") as f:
        blob = f.read()

    digest = hashlib.sha256(blob).digest()

    try:
        sig = sign_cryptography(args.key, blob)
    except Exception:
        sig = sign_openssl(args.key, blob)

    manifest = {
        "sha256": digest.hex(),
        "sig": sig.hex(),
        "version": args.version,
        "total_size": len(blob),
        "key": "TEST" if os.path.abspath(args.key) == os.path.abspath(DEFAULT_KEY)
               else "EXTERNAL",
    }

    text = json.dumps(manifest, indent=2)
    if args.out:
        with open(args.out, "w") as o:
            o.write(text + "\n")
        sys.stderr.write("manifest written to %s\n" % args.out)
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
