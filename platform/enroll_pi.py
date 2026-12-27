#!/usr/bin/env python3
"""Claim this Pi using a one-time code from the signed-in OptiCraft website."""
from __future__ import annotations

import argparse
import getpass
import json
import os
import socket
import stat
import subprocess
import tempfile
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

STATE_DIR = Path("/var/lib/opticraft")
DEVICE_ID_FILE = STATE_DIR / "device-id"
CREDENTIAL_FILE = STATE_DIR / "device-credential"
ENV_FILE = Path("/etc/opticraft/platform.env")


def atomic_private_write(path: Path, value: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    os.chmod(path.parent, 0o700)
    fd, temp_path = tempfile.mkstemp(prefix=path.name + ".", dir=str(path.parent))
    try:
        os.fchmod(fd, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write(value)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temp_path, path)
    finally:
        try:
            os.unlink(temp_path)
        except FileNotFoundError:
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform-url", required=True,
                        help="HTTPS origin of the OptiCraft platform, e.g. https://opticraft.example")
    parser.add_argument("--name", default=socket.gethostname(),
                        help="Device name shown in your OptiCraft device list")
    parser.add_argument("--no-start", action="store_true",
                        help="Save credentials without starting the systemd agent")
    args = parser.parse_args()

    parsed = urllib.parse.urlsplit(args.platform_url)
    if parsed.scheme != "https" or not parsed.hostname or parsed.username or parsed.password:
        parser.error("--platform-url must be an HTTPS origin")
    if parsed.path not in ("", "/") or parsed.query or parsed.fragment:
        parser.error("--platform-url must not contain a path, query, or fragment")
    if CREDENTIAL_FILE.exists():
        parser.error("this Pi already has a cloud credential; revoke it before re-enrolling")
    device_id = DEVICE_ID_FILE.read_text(encoding="ascii").strip()
    code = getpass.getpass("One-time enrollment code: ")
    if not code:
        parser.error("an enrollment code is required")

    body = json.dumps({
        "code": code,
        "deviceId": device_id,
        "name": args.name,
    }).encode("utf-8")
    request = urllib.request.Request(
        args.platform_url.rstrip("/") + "/v1/devices/claim",
        data=body,
        method="POST",
        headers={"Content-Type": "application/json"},
    )
    try:
        with urllib.request.urlopen(request, timeout=15) as response:
            result = json.loads(response.read(4096))
    except urllib.error.HTTPError as exc:
        # Do not print request bodies or the one-time enrollment code.
        raise SystemExit("Enrollment was rejected by the platform (HTTP %d)." % exc.code)
    except (urllib.error.URLError, TimeoutError, ValueError) as exc:
        raise SystemExit("Could not reach the OptiCraft platform: " + type(exc).__name__)

    credential = result.get("credential")
    if result.get("deviceId") != device_id or not isinstance(credential, str) or len(credential) < 32:
        raise SystemExit("Platform returned an invalid device credential.")

    atomic_private_write(CREDENTIAL_FILE, credential + "\n")
    wss_url = "wss://" + parsed.netloc + "/v1/agent"
    atomic_private_write(
        ENV_FILE,
        "OPTICRAFT_PLATFORM_WSS_URL=" + wss_url + "\n"
        "OPTICRAFT_LOCAL_AGENT_URL=http://127.0.0.1:8080/internal/agent-input\n",
    )
    print("This Pi is now enrolled as " + args.name + ".")
    print("The device credential is stored locally with owner-only permissions.")
    if not args.no_start:
        try:
            subprocess.run(
                ["systemctl", "enable", "--now", "opticraft-agent.service"],
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            print("The secure outbound OptiCraft agent is enabled.")
        except (OSError, subprocess.CalledProcessError):
            print("Credentials saved. Start the agent later with:")
            print("  sudo systemctl enable --now opticraft-agent.service")


if __name__ == "__main__":
    main()
