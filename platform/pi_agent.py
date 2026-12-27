#!/usr/bin/env python3
"""Outbound-only OptiCraft WSS agent. Game video and game state are never streamed."""
from __future__ import annotations

import asyncio
import json
import logging
import os
import stat
import uuid
import ipaddress
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

import websockets

LOG = logging.getLogger("opticraft-agent")
DEVICE_ID_FILE = Path(os.environ.get("OPTICRAFT_DEVICE_ID_FILE", "/var/lib/opticraft/device-id"))
CREDENTIAL_FILE = Path(os.environ.get("OPTICRAFT_AGENT_CREDENTIAL_FILE", "/var/lib/opticraft/device-credential"))
WS_URL = os.environ.get("OPTICRAFT_PLATFORM_WSS_URL", "")
LOCAL_URL = os.environ.get("OPTICRAFT_LOCAL_AGENT_URL", "http://127.0.0.1:8080/internal/agent-input")


def load_identity() -> tuple[str, str]:
    if DEVICE_ID_FILE.is_symlink() or CREDENTIAL_FILE.is_symlink():
        raise RuntimeError("OptiCraft identity files must not be symbolic links")
    identity_stat = DEVICE_ID_FILE.stat()
    credential_stat = CREDENTIAL_FILE.stat()
    if not stat.S_ISREG(identity_stat.st_mode) or not stat.S_ISREG(credential_stat.st_mode):
        raise RuntimeError("OptiCraft identity files must be regular files")
    if stat.S_IMODE(credential_stat.st_mode) & 0o077:
        raise RuntimeError("device credential file permissions must be 0600")
    device_id = DEVICE_ID_FILE.read_text(encoding="ascii").strip()
    credential = CREDENTIAL_FILE.read_text(encoding="ascii").strip()
    try:
        if str(uuid.UUID(device_id)) != device_id:
            raise ValueError("non-canonical UUID")
    except (ValueError, TypeError, AttributeError) as exc:
        raise RuntimeError("OptiCraft device identity is invalid") from exc
    if len(credential) < 32:
        raise RuntimeError("OptiCraft device is not enrolled")
    return device_id, credential


def validate_local_agent_url(url: str) -> str:
    """Only send the device credential to the local loopback controller bridge."""
    try:
        parsed = urllib.parse.urlsplit(url)
        address = ipaddress.ip_address(parsed.hostname or "")
        valid = (
            parsed.scheme == "http" and address.is_loopback
            and parsed.username is None and parsed.password is None
            and parsed.path == "/internal/agent-input"
            and not parsed.query and not parsed.fragment
            and parsed.port == 8080
        )
    except (ValueError, TypeError):
        valid = False
    if not valid:
        raise RuntimeError("local agent URL must be the Pi loopback bridge on port 8080")
    return url


GAME_PID_FILE = Path(os.environ.get("OPTICRAFT_GAME_PID_FILE", "/run/opticraft/game.pid"))
GAME_EXECUTABLE = Path(os.environ.get("OPTICRAFT_GAME_EXECUTABLE", "/opt/opticraft/bin/OptiCraft"))


def game_running() -> bool:
    """Report the game as running only when the PID belongs to OptiCraft."""
    try:
        pid = int(GAME_PID_FILE.read_text(encoding="ascii").strip())
        if pid <= 1:
            return False
        os.kill(pid, 0)
        actual = os.readlink(f"/proc/{pid}/exe")
        if actual.endswith(" (deleted)"):
            return False
        return os.path.realpath(actual) == os.path.realpath(str(GAME_EXECUTABLE))
    except (OSError, ValueError):
        return False


def post_local(credential: str, session_id: str, sequence: int, command: dict) -> None:
    local_url = validate_local_agent_url(LOCAL_URL)
    body = json.dumps({
        "sessionId": session_id,
        "sequence": sequence,
        "input": command,
    }).encode("utf-8")
    request = urllib.request.Request(
        local_url, data=body, method="POST",
        headers={
            "Content-Type": "application/json",
            "X-OptiCraft-Agent-Token": credential,
        },
    )
    try:
        with urllib.request.urlopen(request, timeout=2) as response:
            response.read(256)
    except urllib.error.HTTPError as exc:
        # A connected physical keyboard/mouse takes priority over remote input.
        if exc.code == 409:
            exc.read(256)
            return
        if exc.code == 401:
            raise RuntimeError("Pi rejected its local agent credential") from exc
        raise


async def run_connection(device_id: str, credential: str) -> None:
    active_session: str | None = None
    local_sequence = 0
    cloud_sequence = 0
    state_lock = asyncio.Lock()
    stop = asyncio.Event()

    async def local_heartbeat():
        nonlocal local_sequence
        while not stop.is_set():
            await asyncio.sleep(0.5)
            async with state_lock:
                session = active_session
                if not session:
                    continue
                local_sequence += 1
                seq = local_sequence
            await asyncio.to_thread(
                post_local, credential, session, seq, {"action": "heartbeat"}
            )

    async def cloud_heartbeat(websocket):
        while not stop.is_set():
            await websocket.send(json.dumps({
                "type": "heartbeat", "gameRunning": game_running()
            }))
            await asyncio.sleep(10)

    async with websockets.connect(
        WS_URL, open_timeout=10, close_timeout=3,
        ping_interval=20, ping_timeout=20, max_size=1024,
    ) as websocket:
        await websocket.send(json.dumps({
            "type": "authenticate",
            "deviceId": device_id,
            "credential": credential,
        }))
        response = json.loads(await asyncio.wait_for(websocket.recv(), timeout=10))
        if response.get("type") != "authenticated" or response.get("deviceId") != device_id:
            raise RuntimeError("platform rejected device authentication")

        heartbeat_task = asyncio.create_task(local_heartbeat())
        cloud_task = asyncio.create_task(cloud_heartbeat(websocket))
        try:
            async for raw in websocket:
                if len(raw) > 1024:
                    raise RuntimeError("oversized platform message")
                message = json.loads(raw)
                if not isinstance(message, dict):
                    raise RuntimeError("invalid platform message")
                if message.get("type") == "deviceDisconnected":
                    raise ConnectionError("platform disconnected the device session")
                if message.get("type") == "controllerDisconnected":
                    async with state_lock:
                        if message.get("sessionId") == active_session:
                            local_sequence += 1
                            await asyncio.to_thread(
                                post_local, credential, active_session, local_sequence,
                                {"action": "releaseAll"}
                            )
                            active_session = None
                            local_sequence = 0
                            cloud_sequence = 0
                    continue
                if message.get("type") != "input":
                    continue
                session_id = message.get("sessionId")
                sequence = message.get("sequence")
                command = message.get("input")
                if not isinstance(session_id, str) or len(session_id) != 36:
                    raise RuntimeError("invalid controller session")
                if isinstance(sequence, bool) or not isinstance(sequence, int):
                    raise RuntimeError("invalid input sequence")
                if not isinstance(command, dict):
                    raise RuntimeError("invalid input command")
                async with state_lock:
                    if session_id != active_session:
                        previous = active_session
                        previous_sequence = local_sequence + 1
                        if previous:
                            await asyncio.to_thread(
                                post_local, credential, previous,
                                previous_sequence, {"action": "releaseAll"}
                            )
                        active_session = session_id
                        local_sequence = 0
                        cloud_sequence = 0
                    if sequence <= cloud_sequence:
                        raise RuntimeError("replayed controller sequence")
                    cloud_sequence = sequence
                    local_sequence += 1
                    local_seq = local_sequence
                await asyncio.to_thread(
                    post_local, credential, session_id, local_seq, command
                )
        finally:
            stop.set()
            heartbeat_task.cancel()
            cloud_task.cancel()
            await asyncio.gather(heartbeat_task, cloud_task, return_exceptions=True)
            if active_session:
                local_sequence += 1
                try:
                    await asyncio.to_thread(
                        post_local, credential, active_session, local_sequence,
                        {"action": "releaseAll"}
                    )
                except Exception:
                    LOG.warning("Could not send release-all; Pi watchdog will clear held inputs")


async def main():
    if not WS_URL.startswith("wss://"):
        raise RuntimeError("OPTICRAFT_PLATFORM_WSS_URL must use wss://")
    device_id, credential = load_identity()
    delay = 2
    while True:
        try:
            await run_connection(device_id, credential)
            delay = 2
        except asyncio.CancelledError:
            raise
        except Exception as exc:
            LOG.warning("Platform connection unavailable (%s); retrying", type(exc).__name__)
        await asyncio.sleep(delay)
        delay = min(delay * 2, 60)


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
