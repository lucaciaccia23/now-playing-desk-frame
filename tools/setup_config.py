#!/usr/bin/env python3
"""Creates include/config.h from include/config.h.example by asking for your keys.

    python tools/setup_config.py

Every other setting stays as the example has it. Git ignores include/config.h,
and nothing is sent anywhere.
"""
import getpass
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXAMPLE = os.path.join(ROOT, "include", "config.h.example")
CONFIG = os.path.join(ROOT, "include", "config.h")


def c_string(value):
    """Escape a value for a C string literal, refusing anything that could end it."""
    if any(ord(ch) < 32 or ord(ch) == 127 for ch in value):
        raise ValueError("control characters and line breaks are not allowed")
    return value.replace("\\", "\\\\").replace('"', '\\"')


def ask(prompt, check, secret=False, allow_empty=False):
    while True:
        raw = getpass.getpass(prompt) if secret else input(prompt)
        value = raw.strip() if not secret else raw
        if not value and allow_empty:
            return ""
        problem = check(value)
        if problem is None:
            return value
        print("  " + problem)


def check_ssid(v):
    if not v:
        return "The network name cannot be empty."
    if len(v.encode("utf-8")) > 32:
        return "Wi-Fi network names are at most 32 bytes."
    return None


def check_password(v):
    if v and not 8 <= len(v.encode("utf-8")) <= 63:
        return "WPA2 passwords are 8 to 63 characters. Leave it empty for an open network."
    return None


def check_client_id(v):
    if not re.fullmatch(r"[0-9a-f]{32}", v):
        return "A Spotify client ID is 32 lowercase letters and digits (0-9, a-f)."
    return None


def check_relay(v):
    if not re.fullmatch(r"https://[A-Za-z0-9.-]+(:\d+)?(/[A-Za-z0-9._~-]*)*", v):
        return "Paste the https:// address wrangler printed, for example https://desk-frame-auth.you.workers.dev"
    return None


def fill(text, name, value):
    pattern = re.compile(r'(#define\s+' + name + r'\s+)"[^"\n]*"')
    if len(pattern.findall(text)) != 1:
        raise SystemExit("config.h.example does not have exactly one " + name + " line; it may have changed.")
    return pattern.sub(lambda m: m.group(1) + '"' + c_string(value) + '"', text)


def warn_if_tracked():
    """If this is a git checkout, make sure git really ignores config.h."""
    try:
        r = subprocess.run(["git", "check-ignore", "-q", CONFIG], cwd=ROOT,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except FileNotFoundError:
        return
    if r.returncode == 1:
        print("\nWARNING: git does not ignore include/config.h here. Check .gitignore "
              "before you commit anything.")


def main():
    if not os.path.exists(EXAMPLE):
        raise SystemExit("Run this from a copy of the project: include/config.h.example is missing.")
    if os.path.exists(CONFIG):
        if input("include/config.h already exists. Replace it? [y/N] ").strip().lower() != "y":
            raise SystemExit("Left it alone.")

    print("Wi-Fi (2.4 GHz: the ESP32-S3 has no 5 GHz radio)")
    ssid = ask("  Network name: ", check_ssid)
    password = ask("  Password (not shown as you type): ", check_password, secret=True, allow_empty=True)

    print("\nSpotify (developer.spotify.com/dashboard, your app, Settings)")
    client_id = ask("  Client ID: ", check_client_id).lower()

    print("\nAuthorisation relay (optional, see relay/README.md). Press Enter to skip.")
    relay = ask("  Relay URL: ", check_relay, allow_empty=True)
    relay = re.sub(r"(/c)?/*$", "", relay)

    text = open(EXAMPLE, encoding="utf-8").read()
    for name, value in (("WIFI_SSID", ssid), ("WIFI_PASSWORD", password),
                        ("SPOTIFY_CLIENT_ID", client_id), ("SPOTIFY_RELAY_URL", relay)):
        text = fill(text, name, value)

    with open(CONFIG, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    try:
        os.chmod(CONFIG, 0o600)
    except OSError:
        pass

    print("\nWrote include/config.h.")
    print("\nNext: pio run -t upload, then scan the QR code the frame shows.")
    warn_if_tracked()


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, EOFError):
        print("\nStopped. Nothing was written.")
        sys.exit(1)
