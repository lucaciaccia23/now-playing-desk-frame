#!/usr/bin/env python3
"""Check that the roots pinned in include/spotify_roots.h still validate Spotify.

    python tools/check_tls_roots.py

Does a real TLS handshake with each host the firmware talks to, trusting only
that header. --chain prints every certificate a host serves, for rebuilding it.
"""

import argparse
import os
import re
import socket
import ssl
import urllib.parse
import subprocess
import sys
import tempfile

HEADER = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                      "..", "include", "spotify_roots.h")
HOSTS = ["accounts.spotify.com", "api.spotify.com", "i.scdn.co"]


def relay_host():
    """The relay's hostname from include/config.h, or None if there is none."""
    cfg = os.path.join(os.path.dirname(HEADER), "..", "include", "config.h")
    try:
        with open(cfg, encoding="utf-8") as f:
            src = f.read()
    except OSError:
        return None
    m = re.search(r'#define\s+SPOTIFY_RELAY_URL\s+"([^"]*)"', src)
    if not m or not m.group(1):
        return None
    return urllib.parse.urlparse(m.group(1)).hostname


_relay = relay_host()
if _relay:
    HOSTS.append(_relay)


def pinned_pem():
    with open(HEADER, encoding="utf-8") as f:
        src = f.read()
    m = re.search(r'R"CERTS\((.*?)\)CERTS";', src, re.S)
    if not m:
        sys.exit("no raw-string PEM block in " + os.path.normpath(HEADER))
    return m.group(1).strip() + "\n"


def show_chains():
    """What each host actually serves. Needs openssl on PATH for the names."""
    for host in HOSTS:
        print("=== " + host)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE       # observing, not trusting
        try:
            with socket.create_connection((host, 443), timeout=20) as raw:
                with ctx.wrap_socket(raw, server_hostname=host) as tls:
                    try:
                        ders = [c if isinstance(c, bytes) else c.public_bytes()
                                for c in (tls.get_unverified_chain() or [])]
                    except Exception:
                        ders = [tls.getpeercert(binary_form=True)]
            for i, der in enumerate(ders):
                for field in ("-subject", "-issuer"):
                    p = subprocess.run(
                        ["openssl", "x509", "-inform", "DER", "-noout", field],
                        input=der, capture_output=True)
                    label = "[%d]" % i if field == "-subject" else "   "
                    print("  %s %s" % (label, p.stdout.decode(errors="replace").strip()))
        except Exception as e:
            print("  error: %s: %s" % (type(e).__name__, e))
        print()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--chain", action="store_true",
                    help="print the chain each host serves, with issuers")
    args = ap.parse_args()

    if args.chain:
        show_chains()
        return 0

    pem = pinned_pem()
    tmp = tempfile.NamedTemporaryFile("w", suffix=".pem", delete=False,
                                      encoding="ascii", newline="\n")
    tmp.write(pem)
    tmp.close()
    try:
        ctx = ssl.create_default_context(cafile=tmp.name)
        ctx.check_hostname = True
        ctx.verify_mode = ssl.CERT_REQUIRED

        roots = ctx.get_ca_certs()
        print("include/spotify_roots.h pins %d root(s), and nothing else:" % len(roots))
        for c in roots:
            cn = dict(x[0] for x in c["subject"]).get("commonName", "?")
            print("   %-44s expires %s" % (cn, c["notAfter"]))
        print()

        failures = 0
        for host in HOSTS:
            try:
                with socket.create_connection((host, 443), timeout=20) as raw:
                    with ctx.wrap_socket(raw, server_hostname=host) as tls:
                        cn = dict(x[0] for x in tls.getpeercert()["subject"]) \
                             .get("commonName", "?")
                        print("  ok    %-22s %s  cn=%s" % (host, tls.version(), cn))
            except Exception as e:
                failures += 1
                print("  FAIL  %-22s %s: %s" % (host, type(e).__name__, e))
    finally:
        os.unlink(tmp.name)

    print()
    if failures:
        print("%d host(s) would fail on device. Regenerate include/spotify_roots.h:" % failures)
        print("  python tools/check_tls_roots.py --chain    # read the ISSUER lines")
        print("  then pull those issuers out of https://curl.se/ca/cacert.pem")
        return 1
    print("all hosts validate against the pinned roots")
    return 0


if __name__ == "__main__":
    sys.exit(main())
