#!/usr/bin/env python3
"""PAPILLON Nest OTA bench server (台架工具, NOT a production path).

Serves a signed release manifest plus the firmware image so the device can pull
them while sitting on the bench. Two transport modes:

  (default)  plaintext HTTP. The fastest way to exercise the download path
             (streaming write, rolling SHA-256, digest compare, ECDSA verify,
             boot partition revert) on real hardware.
  --tls      HTTPS with a self-signed certificate generated on first run. This
             mode exists for one reason: the production path is https:// and
             the TLS handshake runs on the OTA task's own stack
             (esp_tls_conn_new_sync is called from esp_http_client_open), so a
             plaintext run cannot tell you whether that stack is large enough.
             The certificate is self-signed, so the device still needs
             PAPILLON_NEST_OTA_TLS_INSECURE=y - INSECURE skips verification,
             it does not skip the handshake, which is the part being measured.

Neither mode is a shippable path. Never expose this to a network you do not
control, and never point a released build at it.

Signing is *not* reimplemented here. scripts/sign_ota.py computes the SHA-256
and the ECDSA P-256 signature; this script only reshapes its JSON into the
manifest layout the firmware parses (docs/PLAN/OTA_固件空中升级_技术开发方案
§M3-3) and re-encodes the signature as base64 - the documented form. The
firmware accepts sign_ota.py's hex form too, so both shapes are covered.

Firmware config needed for a bench run:

    HTTP:   CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL="http://<this host>:8000/papillon_nest.json"
            CONFIG_PAPILLON_NEST_OTA_TLS_INSECURE=y
            CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP=y

    HTTPS:  CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL="https://<this host>:18443/papillon_nest.json"
            CONFIG_PAPILLON_NEST_OTA_TLS_INSECURE=y
            (no ALLOW_HTTP - an https:// URL does not need it, and leaving it
             off keeps the run honest about which scheme it exercised)

ALLOW_HTTP is not optional for http://: esp_https_ota_begin() returns
ESP_ERR_INVALID_ARG ("No option for server verification is enabled") unless it
is set. Without it the manifest fetch succeeds and the image download dies
before the first byte, which looks like a network fault but is not.

Usage:
    python3 scripts/serve_ota.py build/papillon_nest.bin --version 1.1.0
    python3 scripts/serve_ota.py app.bin --version 1.1.0 --port 8080 --dir /tmp/ota
    python3 scripts/serve_ota.py app.bin --version 1.1.0 --tls --port 18443 --dir /tmp/ota
"""

import argparse
import base64
import functools
import http.server
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
SIGNER = os.path.join(SCRIPT_DIR, "sign_ota.py")
MANIFEST_NAME = "papillon_nest.json"

# Bench TLS material (self-signed, regenerated on demand). Created inside the
# served directory, which is why the *.pem leak guard below has to exempt
# exactly these two names - they are useless to an attacker and without the
# exemption the second run would refuse to start.
BENCH_CERT_NAME = "bench_tls_cert.pem"
BENCH_KEY_NAME = "bench_tls_key.pem"


def lan_ip():
    """Best-effort address other machines on this LAN can reach us at.

    The UDP connect() sends no packet - it only asks the kernel which local
    address the routing table would use - so this works on a LAN with no
    internet access, which is exactly the bench case.
    """
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.connect(("8.8.8.8", 80))
        return sock.getsockname()[0]
    except OSError:
        try:
            return socket.gethostbyname(socket.gethostname())
        except OSError:
            return "127.0.0.1"
    finally:
        sock.close()


def sign(bin_path, version):
    """Run scripts/sign_ota.py and return its JSON. Never reimplemented here."""
    cmd = [sys.executable, SIGNER, bin_path, "--version", version]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        sys.stderr.write("sign_ota.py failed (exit %d):\n%s\n" % (proc.returncode, proc.stderr))
        raise SystemExit(2)
    try:
        return json.loads(proc.stdout)
    except ValueError:
        sys.stderr.write("sign_ota.py produced non-JSON output:\n%s\n" % proc.stdout)
        raise SystemExit(2)


def write_manifest(signed, out_dir, image_name, version):
    manifest = {
        "version": version,
        "image": image_name,
        "size": signed["total_size"],
        # sign_ota.py hands us the digest it signed; taking it verbatim is what
        # keeps the manifest and the signature describing the same 32 bytes.
        "sha256": signed["sha256"],
        "sig": base64.b64encode(bytes.fromhex(signed["sig"])).decode("ascii"),
    }
    path = os.path.join(out_dir, MANIFEST_NAME)
    with open(path, "w", encoding="ascii") as fh:
        json.dump(manifest, fh, indent=2)
        fh.write("\n")
    return manifest, path


def ensure_cert(serve_dir, cert_path=None, key_path=None):
    """Return (cert, key) for --tls, generating a self-signed pair once.

    RSA-2048 on purpose: the device verifies the server's handshake signature on
    the OTA task's own stack, and RSA is the heaviest common case there, so the
    watermark this run produces is conservative rather than flattering.

    These files are unrelated to scripts/ota_signing_key.pem, which signs the
    firmware image. Never reuse that key here.
    """
    cert = cert_path or os.path.join(serve_dir, BENCH_CERT_NAME)
    key = key_path or os.path.join(serve_dir, BENCH_KEY_NAME)
    if os.path.isfile(cert) and os.path.isfile(key):
        return cert, key

    openssl = shutil.which("openssl")
    if not openssl:
        sys.stderr.write("--tls needs openssl on PATH to create a self-signed certificate\n")
        raise SystemExit(2)
    cmd = [
        openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
        "-keyout", key, "-out", cert, "-days", "30",
        "-subj", "/CN=papillon-bench",
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0 or not (os.path.isfile(cert) and os.path.isfile(key)):
        sys.stderr.write("openssl could not create a bench certificate:\n%s\n" % proc.stderr)
        raise SystemExit(2)
    print("[tls] generated self-signed certificate: %s" % cert, flush=True)
    return cert, key


class BenchHandler(http.server.SimpleHTTPRequestHandler):
    """SimpleHTTPRequestHandler with one log line per request: method, path,
    status and body bytes.

    The byte count is the number the device's own "downloaded N B" log is
    compared against, so it has to come from copyfile() rather than from
    send_response() (which runs before the body and only ever sees '-').
    """

    def __init__(self, *args, directory=None, **kwargs):
        self._status = 0
        self._bytes_sent = 0
        super().__init__(*args, directory=directory, **kwargs)

    def send_response(self, code, message=None):
        self._status = code
        super().send_response(code, message)

    def copyfile(self, source, outputfile):
        while True:
            chunk = source.read(64 * 1024)
            if not chunk:
                break
            outputfile.write(chunk)
            self._bytes_sent += len(chunk)

    def log_request(self, code="-", size="-"):
        # Replaced by report(); the default line cannot know the body size.
        pass

    def _serve(self, verb, handler):
        self._status = 0
        self._bytes_sent = 0
        try:
            handler()
        except (BrokenPipeError, ConnectionResetError):
            # Normal when the device rejects the image and reboots mid-download.
            print("[http] %s %s -> client went away after %d B"
                  % (verb, self.path, self._bytes_sent), flush=True)
            return
        print("[http] %s %s -> %s %d B" % (verb, self.path, self._status, self._bytes_sent),
              flush=True)

    def do_GET(self):  # noqa: N802 - name fixed by BaseHTTPRequestHandler
        self._serve("GET", super().do_GET)

    def do_HEAD(self):  # noqa: N802
        self._serve("HEAD", super().do_HEAD)


def main():
    ap = argparse.ArgumentParser(
        description="Serve a signed PAPILLON Nest OTA manifest + image for bench testing, "
                    "over plaintext HTTP (default) or HTTPS (--tls). NOT a production path.",
        epilog="Firmware config: for a plain http:// URL the build also needs "
               "CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP=y, otherwise esp_https_ota() refuses before "
               "the first byte. An https:// build instead needs "
               "CONFIG_PAPILLON_NEST_OTA_TLS_INSECURE=y and no ALLOW_HTTP (the "
               "certificate is self-signed).")
    ap.add_argument("bin", help="path to the firmware .bin to serve")
    ap.add_argument("--version", required=True,
                    help="version string for the manifest; must be >= the device's "
                         "PROJECT_VER or the device rejects it (soft anti-rollback)")
    ap.add_argument("--port", type=int, default=8000, help="TCP port (default: 8000)")
    ap.add_argument("--tls", action="store_true",
                    help="serve HTTPS with a self-signed certificate (generated into "
                         "--dir on first run). This mode exists to measure the TLS "
                         "handshake's stack cost on the device - a plaintext run cannot. "
                         "Not a production path.")
    ap.add_argument("--cert", default=None,
                    help="TLS certificate PEM to use instead of the generated one "
                         "(only meaningful with --tls)")
    ap.add_argument("--key", default=None,
                    help="TLS private key PEM to use instead of the generated one "
                         "(only meaningful with --tls)")
    ap.add_argument("--dir", default=os.getcwd(),
                    help="directory to serve (default: current working directory)")
    args = ap.parse_args()

    if not os.path.isfile(args.bin):
        sys.stderr.write("firmware not found: %s\n" % args.bin)
        return 2
    if not os.path.isfile(SIGNER):
        sys.stderr.write("signer not found: %s\n" % SIGNER)
        return 2

    serve_dir = os.path.abspath(args.dir)
    os.makedirs(serve_dir, exist_ok=True)

    # This server exposes the whole directory to every host on the LAN. A signing
    # key sitting next to the image would be served to anyone who asks, so that
    # combination is refused rather than warned about. The two bench TLS files
    # are exempt: they are self-signed and useless to an attacker, and without
    # the exemption the second --tls run would refuse to serve its own directory.
    allowed_pem = {BENCH_CERT_NAME, BENCH_KEY_NAME}
    leaked = sorted(n for n in os.listdir(serve_dir)
                    if n.endswith(".pem") and n not in allowed_pem)
    if leaked:
        sys.stderr.write(
            "refusing to serve %s: it contains %s\n"
            "Point --dir at a directory holding only the image, e.g.\n"
            "    python3 scripts/serve_ota.py %s --version %s --dir /tmp/nest_ota\n"
            % (serve_dir, ", ".join(leaked), args.bin, args.version))
        return 2

    # Keep the served name equal to the given path when the image already lives
    # inside the served directory: re-using "build/papillon_nest.bin" instead of
    # copying it to the root keeps the repo clean and still gives the firmware a
    # relative `image` it can resolve (it joins against the manifest's '/'). Only
    # an image from outside the tree is copied in under a versioned name.
    rel = os.path.relpath(os.path.abspath(args.bin), serve_dir)
    if not rel.startswith(".."):
        image_name = rel.replace(os.sep, "/")
    else:
        image_name = "papillon_nest-%s.bin" % args.version
        shutil.copyfile(args.bin, os.path.join(serve_dir, image_name))

    cert = key = None
    if args.tls:
        cert, key = ensure_cert(serve_dir, args.cert, args.key)
    elif args.cert or args.key:
        sys.stderr.write("--cert/--key only apply with --tls; ignoring them\n")

    signed = sign(args.bin, args.version)
    manifest, manifest_path = write_manifest(signed, serve_dir, image_name, args.version)

    host = lan_ip()
    scheme = "https" if args.tls else "http"
    base = "%s://%s:%d" % (scheme, host, args.port)

    print("=== PAPILLON Nest OTA bench server (%s, bench only) ===" %
          ("HTTPS, self-signed cert" if args.tls else "plaintext HTTP"))
    print("  manifest  %s/%s" % (base, MANIFEST_NAME))
    print("  image     %s/%s" % (base, image_name))
    print("  version   %s" % manifest["version"])
    print("  size      %d B" % manifest["size"])
    print("  sha256    %s..." % manifest["sha256"][:16])
    print("  sig       %d B base64 (DER, signed by scripts/sign_ota.py)" %
          len(base64.b64decode(manifest["sig"])))
    print("  serving   %s" % serve_dir)
    if args.tls:
        print("  cert      %s (self-signed, RSA-2048, 30 days)" % cert)
    print("")
    print("  Set this in the firmware and rebuild before flashing:")
    print('    CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL="%s/%s"' % (base, MANIFEST_NAME))
    print("    CONFIG_PAPILLON_NEST_OTA_TLS_INSECURE=y")
    if args.tls:
        print("    (no ALLOW_HTTP needed - the URL is https://)")
    else:
        print("    CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP=y   # mandatory for http:// with esp_https_ota")
    print("")
    print("  Ctrl-C to stop.", flush=True)

    server = http.server.ThreadingHTTPServer(
        ("0.0.0.0", args.port), functools.partial(BenchHandler, directory=serve_dir))
    if args.tls:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        ctx.load_cert_chain(cert, key)
        server.socket = ctx.wrap_socket(server.socket, server_side=True)
    server.daemon_threads = True
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nstopped")
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
