import os
import sys
import tempfile
import unittest
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "platform"))
TEMP_DB = tempfile.TemporaryDirectory()
os.environ["OPTICRAFT_PLATFORM_DATABASE"] = str(Path(TEMP_DB.name) / "api.sqlite3")
os.environ["OPTICRAFT_PUBLIC_ORIGIN"] = "https://opticraft.test"
os.environ["OPTICRAFT_ALLOWED_HOSTS"] = "opticraft.test"

from fastapi.testclient import TestClient
from app import app, validate_input, _rate_buckets, _rate_lock


class PlatformApiTests(unittest.TestCase):
    def setUp(self):
        with _rate_lock:
            _rate_buckets.clear()
        self.client = TestClient(app, base_url="https://opticraft.test")
        self.origin = {"Origin": "https://opticraft.test"}

    def register(self, client, email):
        return client.post("/v1/accounts", headers=self.origin, json={
            "email": email, "password": "test-password-long-123"
        })

    def test_registration_sets_secure_http_only_same_site_cookie(self):
        response = self.register(self.client, "one@example.test")
        self.assertEqual(response.status_code, 201)
        cookie = response.headers["set-cookie"].lower()
        self.assertIn("secure", cookie)
        self.assertIn("httponly", cookie)
        self.assertIn("samesite=strict", cookie)
        self.assertIn("path=/v1", cookie)

    def test_origin_is_required_for_browser_mutations(self):
        response = self.client.post("/v1/accounts", json={
            "email": "blocked@example.test", "password": "test-password-long-123"
        })
        self.assertEqual(response.status_code, 403)

    def test_enroll_list_rename_controller_session_and_revoke(self):
        registered = self.register(self.client, "owner@example.test")
        self.assertEqual(registered.status_code, 201)
        enrollment = self.client.post("/v1/enrollments", headers=self.origin)
        self.assertEqual(enrollment.status_code, 201)
        code = enrollment.json()["code"]
        device_id = str(uuid.uuid4())
        pi = TestClient(app, base_url="https://opticraft.test")
        claimed = pi.post("/v1/devices/claim", json={
            "code": code, "deviceId": device_id, "name": "Living Room Pi"
        })
        self.assertEqual(claimed.status_code, 201)
        self.assertGreaterEqual(len(claimed.json()["credential"]), 32)
        self.assertEqual(pi.post("/v1/devices/claim", json={
            "code": code, "deviceId": str(uuid.uuid4()), "name": "Second Pi"
        }).status_code, 400)
        devices = self.client.get("/v1/devices")
        self.assertEqual(devices.status_code, 200)
        self.assertEqual(devices.json()["devices"][0]["name"], "Living Room Pi")
        renamed = self.client.patch("/v1/devices/" + device_id,
            headers=self.origin, json={"name": "Office Pi"})
        self.assertEqual(renamed.status_code, 200)
        session = self.client.post("/v1/devices/" + device_id + "/sessions",
                                   headers=self.origin)
        self.assertEqual(session.status_code, 201)
        self.assertEqual(len(session.json()["controllerToken"]), 43)
        removed = self.client.delete("/v1/devices/" + device_id, headers=self.origin)
        self.assertEqual(removed.status_code, 200)
        self.assertEqual(self.client.get("/v1/devices").json()["devices"], [])

    def test_second_account_cannot_rename_another_accounts_device(self):
        self.assertEqual(self.register(self.client, "owner2@example.test").status_code, 201)
        enrollment = self.client.post("/v1/enrollments", headers=self.origin).json()
        device_id = str(uuid.uuid4())
        TestClient(app, base_url="https://opticraft.test").post("/v1/devices/claim", json={
            "code": enrollment["code"], "deviceId": device_id, "name": "Private Pi"
        })
        second = TestClient(app, base_url="https://opticraft.test")
        self.assertEqual(self.register(second, "other@example.test").status_code, 201)
        response = second.patch("/v1/devices/" + device_id, headers=self.origin,
                                json={"name": "Stolen"})
        self.assertEqual(response.status_code, 404)

    def test_input_allowlist_and_bounds(self):
        for valid in (
            {"action": "down", "key": "w"},
            {"action": "buttonDown", "button": "left"},
            {"action": "look", "dx": 120, "dy": -120},
            {"action": "releaseAll"},
            {"action": "heartbeat"},
        ):
            self.assertTrue(validate_input(valid))
        for invalid in (
            {"action": "down", "key": "shell"},
            {"action": "buttonUp", "button": "escape"},
            {"action": "look", "dx": 121, "dy": 0},
            {"action": "look", "dx": True, "dy": 0},
            {"action": "exec", "command": "bad"},
            {"action": "down", "key": []},
            {"action": "buttonUp", "button": {}},
            [],
        ):
            self.assertFalse(validate_input(invalid))


if __name__ == "__main__":
    unittest.main()
