#!/usr/bin/env python3
"""Generate the cloud manifest for a papillon_nest OTA release.

What it does
------------
1. Delegates the cryptography to ``sign_ota.py`` (SHA-256 of the image plus the
   ECDSA P-256 signature over it). Nothing here re-implements signing, and the
   private key never leaves the local machine — the cloud function only ever
   carries the already-signed fields around.
2. Adds the fields the cloud side needs and the firmware does not read
   (build_date / git_sha / release_notes), and leaves ``binFileID`` empty — it
   can only be filled in after the image has been uploaded, which is what
   ``upload_nest_ota.sh`` does.

Output is the manifest that goes to cloud storage as
``ota-firmware/nest/manifest.json``. The cloud function turns it into the
five-field document the device actually parses (version/image/size/sha256/sig).

Usage
-----
    python3 scripts/release_nest_ota.py build/papillon_nest.bin --version 1.1.0
    python3 scripts/release_nest_ota.py build/papillon_nest.bin --version 1.1.0 \
        --notes "修复了 XX" --key /secure/nest_release.pem

Why the image filename must carry the version
---------------------------------------------
See the header of upload_nest_ota.sh: manifest and image are two separate
uploads, so there is always a window in between. A fixed filename would let a
device that read the old manifest pull the new image — the digest would not
match the manifest it holds. Versioned filenames make the window disappear.
"""

import argparse
import datetime
import json
import os
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_DIR = os.path.dirname(SCRIPT_DIR)
SIGN_SCRIPT = os.path.join(SCRIPT_DIR, "sign_ota.py")
DEFAULT_OUT = os.path.join(PROJECT_DIR, "build", "nest_manifest.json")


def git_sha():
    try:
        out = subprocess.run(["git", "-C", PROJECT_DIR, "rev-parse", "--short", "HEAD"],
                             capture_output=True, text=True, timeout=10)
        if out.returncode == 0:
            return out.stdout.strip()
    except Exception:
        pass
    return ""


def main():
    ap = argparse.ArgumentParser(description="Build the cloud manifest for a Nest OTA release")
    ap.add_argument("bin", help="path to the firmware image to publish")
    ap.add_argument("--version", required=True,
                    help="semver version string (max 31 chars, must be >= the running PROJECT_VER)")
    ap.add_argument("--key", default=None,
                    help="ECDSA P-256 private key PEM (default: sign_ota.py's TEST key)")
    ap.add_argument("--notes", default="", help="release notes shown to the user")
    ap.add_argument("--out", default=DEFAULT_OUT, help="where to write the manifest JSON")
    args = ap.parse_args()

    if not os.path.exists(args.bin):
        sys.stderr.write("firmware not found: %s\n" % args.bin)
        sys.stderr.write("run `idf.py build` first\n")
        return 2
    if not os.path.exists(SIGN_SCRIPT):
        sys.stderr.write("sign_ota.py missing: %s\n" % SIGN_SCRIPT)
        return 2
    if len(args.version) > 31:
        sys.stderr.write("--version exceeds 31 chars (firmware buffer limit)\n")
        return 2
    if not args.key and os.environ.get("PAPILLON_NEST_ALLOW_TEST_KEY") != "1":
        # The signing key is the whole trust anchor for OTA: a release signed
        # with the in-repo test key can be replaced by anyone who has the repo.
        # Shipping one silently is worse than an error, so require intent.
        sys.stderr.write(
            "refusing to sign with the in-repo TEST key.\n"
            "  pass --key <release-key.pem>, or for a local rehearsal set\n"
            "  PAPILLON_NEST_ALLOW_TEST_KEY=1\n"
        )
        return 2

    cmd = [sys.executable, SIGN_SCRIPT, args.bin, "--version", args.version]
    if args.key:
        cmd += ["--key", args.key]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        sys.stderr.write("sign_ota.py failed:\n%s\n" % proc.stderr)
        return proc.returncode

    signed = json.loads(proc.stdout)

    manifest = {
        # --- fields the firmware reads (nest_ota_http.c:397-435) ---
        "version": signed["version"],
        "sha256": signed["sha256"],
        "sig": signed["sig"],
        "total_size": signed["total_size"],
        # --- cloud-side fields, filled in by upload_nest_ota.sh ---
        "binFileID": "",
        # --- provenance, for humans and for the mini program ---
        "build_date": datetime.datetime.now(datetime.timezone.utc)
                              .replace(microsecond=0).isoformat().replace("+00:00", "Z"),
        "git_sha": git_sha(),
        "release_notes": args.notes,
        "signed_with": signed.get("key", "UNKNOWN"),
    }

    out_dir = os.path.dirname(os.path.abspath(args.out))
    if out_dir and not os.path.isdir(out_dir):
        os.makedirs(out_dir, exist_ok=True)
    with open(args.out, "w") as f:
        f.write(json.dumps(manifest, indent=2) + "\n")

    print("manifest written to %s" % args.out)
    print("  version    : %s" % manifest["version"])
    print("  size       : %d B" % manifest["total_size"])
    print("  sha256     : %s" % manifest["sha256"][:32] + "...")
    print("  signed with: %s" % manifest["signed_with"])
    if manifest["signed_with"] == "TEST":
        print("  *** TEST KEY - do not publish to production devices ***")
    print("")
    print("next: bash scripts/upload_nest_ota.sh")
    return 0


if __name__ == "__main__":
    sys.exit(main())
