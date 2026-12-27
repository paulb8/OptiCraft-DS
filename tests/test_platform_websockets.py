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
from starlette.websockets import WebSocketDisconnect
from app import app, _rate_buckets, _rate_lock


class SecureWebSocketTestApp:
    """Simulate the trusted TLS proxy's forwarded WSS scheme in TestClient."""
    def __init__(self, wrapped):
        self.wrapped = wrapped

    async def __call__(self, scope, receive, send):
        if scope["type"] == "websocket":
            scope = dict(scope)
            scope["scheme"] = "wss"
        await self.wrapped(scope, receive, send)


class TwoPiWebSocketTests(unittest.TestCase):
    def setUp(self):
        with _rate_lock:
            _rate_buckets.clear()
        self.client = TestClient(SecureWebSocketTestApp(app), base_url="https://opticraft.test")
        self.origin = {"Origin": "https://opticraft.test"}
        registered = self.client.post("/v1/accounts", headers=self.origin, json={
            "email": "two-pi-" + str(uuid.uuid4()) + "@example.test",
            "password": "test-password-long-123",
        })
        self.assertEqual(registered.status_code, 201)
        cloud_cookie = self.client.cookies.get("opticraft_cloud_session")
        self.assertTrue(cloud_cookie)
        self.controller_headers = {
            "Origin": "https://opticraft.test",
            "Cookie": "opticraft_cloud_session=" + cloud_cookie,
        }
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

    def authenticate_agent(self, socket, device):
        socket.send_json({
            "type": "authenticate",
            "deviceId": device["id"],
            "credential": device["credential"],
        })
        result = socket.receive_json()
        self.assertEqual(result, {"type": "authenticated", "deviceId": device["id"]})

    def authenticate_controller(self, socket, device):
        socket.send_json({
            "type": "authenticate",
            "controllerToken": device["token"],
        })
        result = socket.receive_json()
        self.assertEqual(result, {"type": "connected", "deviceId": device["id"]})

    def test_two_pis_receive_only_their_own_controller_input(self):
        first, second = self.devices
        with self.client.websocket_connect("wss://opticraft.test/v1/agent", headers={"Origin": "null"}) as pi_one, \
             self.client.websocket_connect("wss://opticraft.test/v1/agent", headers={"Origin": "null"}) as pi_two:
            self.authenticate_agent(pi_one, first)
            self.authenticate_agent(pi_two, second)
            with self.client.websocket_connect(
                "wss://opticraft.test/v1/controller/" + first["session"], headers=self.controller_headers
            ) as controller_one, self.client.websocket_connect(
                "wss://opticraft.test/v1/controller/" + second["session"], headers=self.controller_headers
            ) as controller_two:
                self.authenticate_controller(controller_one, first)
                self.authenticate_controller(controller_two, second)
                controller_one.send_json({
                    "type": "input", "sequence": 1,
                    "input": {"action": "down", "key": "w"},
                })
                routed_one = pi_one.receive_json()
                self.assertEqual(routed_one["type"], "input")
                self.assertEqual(routed_one["sessionId"], first["session"])
                self.assertEqual(routed_one["input"], {"action": "down", "key": "w"})

                controller_two.send_json({
                    "type": "input", "sequence": 1,
                    "input": {"action": "down", "key": "d"},
                })
                routed_two = pi_two.receive_json()
                self.assertEqual(routed_two["type"], "input")
                self.assertEqual(routed_two["sessionId"], second["session"])
                self.assertEqual(routed_two["input"], {"action": "down", "key": "d"})


    def test_controller_disconnect_releases_inputs_on_its_own_pi(self):
        device = self.devices[0]
        with self.client.websocket_connect("wss://opticraft.test/v1/agent", headers={"Origin": "null"}) as pi:
            self.authenticate_agent(pi, device)
            with self.client.websocket_connect(
                "wss://opticraft.test/v1/controller/" + device["session"], headers=self.controller_headers
            ) as controller:
                self.authenticate_controller(controller, device)
                controller.send_json({
                    "type": "input", "sequence": 1,
                    "input": {"action": "down", "key": "w"},
                })
                pressed = pi.receive_json()
                self.assertEqual(pressed["type"], "input")
                self.assertEqual(pressed["input"], {"action": "down", "key": "w"})
            released = pi.receive_json()
            self.assertEqual(released["type"], "input")
            self.assertEqual(released["sessionId"], device["session"])
            self.assertEqual(released["input"], {"action": "releaseAll"})

    def test_replaced_controller_session_invalidates_old_token(self):
        device = self.devices[0]
        replacement = self.client.post(
            "/v1/devices/" + device["id"] + "/sessions", headers=self.origin
        )
        self.assertEqual(replacement.status_code, 201)
        with self.client.websocket_connect(
            "wss://opticraft.test/v1/controller/" + device["session"], headers=self.controller_headers
        ) as socket:
            socket.send_json({
                "type": "authenticate", "controllerToken": device["token"]
            })
            with self.assertRaises(WebSocketDisconnect):
                socket.receive_json()


if __name__ == "__main__":
    unittest.main()
