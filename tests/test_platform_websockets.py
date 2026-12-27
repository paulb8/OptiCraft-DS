import asyncio
import json
import os
import sys
import tempfile
import unittest
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "platform"))
TEMP_DB = tempfile.TemporaryDirectory()
os.environ["OPTICRAFT_PLATFORM_DATABASE"] = str(Path(TEMP_DB.name) / "websocket.sqlite3")
os.environ["OPTICRAFT_PUBLIC_ORIGIN"] = "https://opticraft.test"
os.environ["OPTICRAFT_ALLOWED_HOSTS"] = "opticraft.test"

from fastapi.testclient import TestClient
from app import app, _rate_buckets, _rate_lock


class StaticWebsiteTests(unittest.TestCase):
    def test_home_dashboard_and_controller_are_served(self):
        client = TestClient(app, base_url="https://opticraft.test")
        for path, expected in (
            ("/", "OptiCraft"),
            ("/dashboard.html", "Device Hub"),
            ("/controller.html", "Controller"),
        ):
            response = client.get(path)
            self.assertEqual(response.status_code, 200, path)
            self.assertIn(expected.lower(), response.text.lower(), path)


class ASGIWebSocket:
    """Small bounded-time ASGI WebSocket harness; no real network or TLS needed."""

    def __init__(self, path, headers):
        self.incoming = asyncio.Queue()
        self.incoming.put_nowait({"type": "websocket.connect"})
        self.outgoing = asyncio.Queue()
        self.scope = {
            "type": "websocket",
            "asgi": {"version": "3.0", "spec_version": "2.3"},
            "http_version": "1.1",
            "scheme": "wss",
            "server": ("opticraft.test", 443),
            "client": ("127.0.0.1", 50000),
            "root_path": "",
            "path": path,
            "raw_path": path.encode("ascii"),
            "query_string": b"",
            "headers": [(b"host", b"opticraft.test")] + headers,
            "subprotocols": [],
            "state": {},
        }
        self.task = asyncio.create_task(app(self.scope, self.incoming.get, self.outgoing.put))

    @classmethod
    async def connect(cls, path, headers):
        socket = cls(path, headers)
        event_task = asyncio.create_task(socket.outgoing.get())
        done, _ = await asyncio.wait(
            (event_task, socket.task), timeout=3,
            return_when=asyncio.FIRST_COMPLETED,
        )
        if event_task not in done:
            error = socket.task.exception() if socket.task.done() else None
            raise AssertionError("WebSocket app did not accept; task error: " + repr(error))
        event = event_task.result()
        if event["type"] != "websocket.accept":
            await socket.finish()
            raise AssertionError("WebSocket handshake rejected: " + repr(event))
        return socket

    async def send_json(self, value):
        await self.incoming.put({
            "type": "websocket.receive",
            "text": json.dumps(value),
        })

    async def receive_json(self):
        event = await asyncio.wait_for(self.outgoing.get(), timeout=3)
        if event["type"] == "websocket.close":
            raise AssertionError("WebSocket closed before expected message: " + repr(event))
        if event["type"] != "websocket.send":
            raise AssertionError("Unexpected WebSocket event: " + repr(event))
        return json.loads(event["text"])

    async def receive_close(self):
        event = await asyncio.wait_for(self.outgoing.get(), timeout=3)
        if event["type"] != "websocket.close":
            raise AssertionError("Expected WebSocket close, received: " + repr(event))
        return event

    async def finish(self):
        if not self.task.done():
            await self.incoming.put({"type": "websocket.disconnect", "code": 1000})
        await asyncio.wait_for(self.task, timeout=3)


class TwoPiWebSocketTests(unittest.TestCase):
    def setUp(self):
        with _rate_lock:
            _rate_buckets.clear()
        self.client = TestClient(app, base_url="https://opticraft.test")
        self.origin = {"Origin": "https://opticraft.test"}
        registered = self.client.post("/v1/accounts", headers=self.origin, json={
            "email": "two-pi-" + str(uuid.uuid4()) + "@example.test",
            "password": "test-password-long-123",
        })
        self.assertEqual(registered.status_code, 201)
        cloud_cookie = self.client.cookies.get("opticraft_cloud_session")
        self.assertTrue(cloud_cookie)
        self.agent_headers = [(b"origin", b"null")]
        self.controller_headers = [
            (b"origin", b"https://opticraft.test"),
            (b"cookie", ("opticraft_cloud_session=" + cloud_cookie).encode("ascii")),
        ]
        self.devices = []
        for name in ("Living Room Pi", "Office Pi"):
            enrollment = self.client.post("/v1/enrollments", headers=self.origin)
            self.assertEqual(enrollment.status_code, 201)
            device_id = str(uuid.uuid4())
            claim = TestClient(app, base_url="https://opticraft.test").post(
                "/v1/devices/claim", json={
                    "code": enrollment.json()["code"],
                    "deviceId": device_id,
                    "name": name,
                }
            )
            self.assertEqual(claim.status_code, 201)
            session = self.client.post(
                "/v1/devices/" + device_id + "/sessions", headers=self.origin
            )
            self.assertEqual(session.status_code, 201)
            self.devices.append({
                "id": device_id,
                "credential": claim.json()["credential"],
                "session": session.json()["sessionId"],
                "token": session.json()["controllerToken"],
            })

    async def connect_agent(self, device):
        socket = await ASGIWebSocket.connect("/v1/agent", self.agent_headers)
        await socket.send_json({
            "type": "authenticate",
            "deviceId": device["id"],
            "credential": device["credential"],
        })
        result = await socket.receive_json()
        self.assertEqual(result, {"type": "authenticated", "deviceId": device["id"]})
        return socket

    async def connect_controller(self, device):
        socket = await ASGIWebSocket.connect(
            "/v1/controller/" + device["session"], self.controller_headers
        )
        await socket.send_json({
            "type": "authenticate",
            "controllerToken": device["token"],
        })
        result = await socket.receive_json()
        self.assertEqual(result, {"type": "connected", "deviceId": device["id"]})
        return socket

    def test_two_pis_receive_only_their_own_controller_input(self):
        asyncio.run(self._test_two_pis_receive_only_their_own_controller_input())

    async def _test_two_pis_receive_only_their_own_controller_input(self):
        first, second = self.devices
        pi_one = await self.connect_agent(first)
        pi_two = await self.connect_agent(second)
        controller_one = await self.connect_controller(first)
        controller_two = await self.connect_controller(second)
        try:
            await controller_one.send_json({
                "type": "input", "sequence": 1,
                "input": {"action": "down", "key": "w"},
            })
            routed_one = await pi_one.receive_json()
            self.assertEqual(routed_one["type"], "input")
            self.assertEqual(routed_one["sessionId"], first["session"])
            self.assertEqual(routed_one["input"], {"action": "down", "key": "w"})

            await controller_two.send_json({
                "type": "input", "sequence": 1,
                "input": {"action": "down", "key": "d"},
            })
            routed_two = await pi_two.receive_json()
            self.assertEqual(routed_two["type"], "input")
            self.assertEqual(routed_two["sessionId"], second["session"])
            self.assertEqual(routed_two["input"], {"action": "down", "key": "d"})
        finally:
            await controller_one.finish()
            await controller_two.finish()
            await pi_one.finish()
            await pi_two.finish()

    def test_controller_disconnect_releases_inputs_on_its_own_pi(self):
        asyncio.run(self._test_controller_disconnect_releases_inputs_on_its_own_pi())

    async def _test_controller_disconnect_releases_inputs_on_its_own_pi(self):
        device = self.devices[0]
        pi = await self.connect_agent(device)
        controller = await self.connect_controller(device)
        try:
            await controller.send_json({
                "type": "input", "sequence": 1,
                "input": {"action": "down", "key": "w"},
            })
            pressed = await pi.receive_json()
            self.assertEqual(pressed["input"], {"action": "down", "key": "w"})
            await controller.finish()
            released = await pi.receive_json()
            self.assertEqual(released["type"], "input")
            self.assertEqual(released["sessionId"], device["session"])
            self.assertEqual(released["input"], {"action": "releaseAll"})
            disconnected = await pi.receive_json()
            self.assertEqual(disconnected["type"], "controllerDisconnected")
        finally:
            await controller.finish()
            await pi.finish()

    def test_replaced_controller_session_invalidates_old_token(self):
        device = self.devices[0]
        replacement = self.client.post(
            "/v1/devices/" + device["id"] + "/sessions", headers=self.origin
        )
        self.assertEqual(replacement.status_code, 201)
        asyncio.run(self._test_old_controller_token_is_rejected(device))

    async def _test_old_controller_token_is_rejected(self, device):
        socket = await ASGIWebSocket.connect(
            "/v1/controller/" + device["session"], self.controller_headers
        )
        try:
            await socket.send_json({
                "type": "authenticate", "controllerToken": device["token"]
            })
            event = await socket.receive_close()
            self.assertEqual(event.get("code"), 1008)
        finally:
            await socket.finish()



    def test_agent_disconnect_notifies_its_controller(self):
        asyncio.run(self._test_agent_disconnect_notifies_its_controller())

    async def _test_agent_disconnect_notifies_its_controller(self):
        device = self.devices[0]
        pi = await self.connect_agent(device)
        controller = await self.connect_controller(device)
        try:
            await pi.finish()
            message = await controller.receive_json()
            self.assertEqual(message, {"type": "deviceDisconnected"})
            self.assertFalse(self.client.get("/v1/devices").json()["devices"][0]["connected"])
        finally:
            await controller.finish()
            await pi.finish()

    def test_replaced_agent_cannot_mark_new_connection_offline(self):
        asyncio.run(self._test_replaced_agent_cannot_mark_new_connection_offline())

    async def _test_replaced_agent_cannot_mark_new_connection_offline(self):
        device = self.devices[0]
        old_agent = await self.connect_agent(device)
        new_agent = await self.connect_agent(device)
        try:
            closed = await old_agent.receive_close()
            self.assertEqual(closed.get("code"), 4001)
            await old_agent.finish()
            self.assertTrue(self.client.get("/v1/devices").json()["devices"][0]["connected"])
            await new_agent.send_json({"type": "heartbeat", "gameRunning": False})
            self.assertTrue(self.client.get("/v1/devices").json()["devices"][0]["connected"])
        finally:
            await old_agent.finish()
            await new_agent.finish()


class InputValidationTests(unittest.TestCase):
    def test_accepts_only_supported_control_payloads(self):
        from app import validate_input
        valid = (
            {"action": "down", "key": "w"},
            {"action": "up", "key": "space"},
            {"action": "buttonDown", "button": "left"},
            {"action": "buttonUp", "button": "right"},
            {"action": "look", "dx": -120, "dy": 120},
            {"action": "heartbeat"},
            {"action": "releaseAll"},
        )
        for payload in valid:
            with self.subTest(payload=payload):
                self.assertTrue(validate_input(payload))

    def test_rejects_unknown_keys_buttons_and_actions(self):
        from app import validate_input
        invalid = (
            {"action": "down", "key": "Alt"},
            {"action": "down", "key": "w; import os"},
            {"action": "buttonDown", "button": "extra"},
            {"action": "teleport"},
            {"action": "look", "dx": 121, "dy": 0},
            {"action": "look", "dx": 0, "dy": -121},
            {"action": "look", "dx": True, "dy": 0},
            {"action": "look", "dx": 0.5, "dy": 0},
            None,
            [],
            "down",
        )
        for payload in invalid:
            with self.subTest(payload=payload):
                self.assertFalse(validate_input(payload))

    def test_input_validation_does_not_coerce_types(self):
        from app import validate_input
        self.assertFalse(validate_input({"action": "down", "key": 1}))
        self.assertFalse(validate_input({"action": "buttonUp", "button": None}))

if __name__ == "__main__":
    unittest.main()
