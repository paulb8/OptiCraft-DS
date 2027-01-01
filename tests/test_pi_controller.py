import importlib.util
import http.client
import hashlib
import shutil
import json
import os
import tempfile
import threading
import sys
import subprocess
import types
import unittest
from pathlib import Path


class FakeUInput:
    def __init__(self, *args, **kwargs):
        self.events = []

    def write(self, event_type, code, value):
        self.events.append((event_type, code, value))

    def syn(self):
        self.events.append(("SYN", 0, 0))

    def close(self):
        pass


class FakeDevice:
    def __init__(self, path, name, caps):
        self.path, self.name, self._caps = path, name, caps

    def capabilities(self):
        return self._caps

    def close(self):
        pass


class ControllerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        codes = types.SimpleNamespace(
            EV_KEY=1, EV_REL=2, REL_X=0, REL_Y=1,
            KEY_W=17, KEY_A=30, KEY_S=31, KEY_D=32, KEY_SPACE=57,
            KEY_LEFTSHIFT=42, KEY_LEFTCTRL=29, KEY_E=18, KEY_ESC=1,
            KEY_Q=16, KEY_1=2, KEY_2=3, KEY_3=4, KEY_4=5, KEY_5=6,
            KEY_6=7, KEY_7=8, KEY_8=9, KEY_9=10, KEY_ENTER=28,
            BTN_LEFT=272, BTN_RIGHT=273, BTN_MIDDLE=274,
        )
        fake = types.ModuleType("evdev")
        fake.UInput = FakeUInput
        fake.InputDevice = FakeDevice
        fake.list_devices = lambda: []
        fake.ecodes = codes
        sys.modules["evdev"] = fake
        # The controller persists its identity under /var/lib on a Pi;
        # tests must use an isolated writable directory instead.
        cls.device_id_tmp = tempfile.TemporaryDirectory()
        previous_device_id_file = os.environ.get("OPTICRAFT_DEVICE_ID_FILE")
        os.environ["OPTICRAFT_DEVICE_ID_FILE"] = str(Path(cls.device_id_tmp.name) / "device-id")
        path = Path(__file__).resolve().parents[1] / "os/control/control_server.py"
        spec = importlib.util.spec_from_file_location("opticraft_control_server", path)
        cls.server = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.server)
        if previous_device_id_file is None:
            os.environ.pop("OPTICRAFT_DEVICE_ID_FILE", None)
        else:
            os.environ["OPTICRAFT_DEVICE_ID_FILE"] = previous_device_id_file
        # Module-level functions are plain functions, not bound methods.
        cls.original_physical_devices = cls.server.physical_devices
        cls.original_input_device = cls.server.InputDevice
        cls.original_list_devices = cls.server.list_devices

    @classmethod
    def tearDownClass(cls):
        cls.device_id_tmp.cleanup()

    def setUp(self):
        self.server.physical_devices = type(self).original_physical_devices
        self.server.InputDevice = type(self).original_input_device
        self.server.list_devices = type(self).original_list_devices
        self.server.release()
        with self.server.auth_lock:
            self.server.controller_token = None
            self.server.controller_lease_until = 0.0
        self.server.ui.events.clear()

    def test_origin_guard_accepts_only_exact_local_origin(self):
        from types import SimpleNamespace
        check = lambda origin, host="opticraft.local:8080": self.server.H.origin_allowed(
            SimpleNamespace(headers={"Origin":origin,"Host":host}))
        self.assertTrue(check("http://opticraft.local:8080"))
        self.assertTrue(check("http://OPTICRAFT.LOCAL:8080", "opticraft.local:8080"))
        self.assertFalse(check("https://opticraft.local:8080"))
        self.assertFalse(check("http://evil.example"))
        self.assertFalse(check("http://opticraft.local:8080/extra"))
        self.assertFalse(check("http://opticraft.local:8080?next=evil"))
        self.assertFalse(check("http://opticraft.local:8080?"))
        self.assertFalse(check("http://opticraft.local:8080#"))
        self.assertFalse(check("http://opticraft.local:8080", "other.local:8080"))
        self.assertFalse(check("http://user@opticraft.local:8080"))
        self.assertFalse(check("http://opticraft.local:99999"))
        self.assertFalse(check("null"))
        self.assertFalse(check("http://opticraft.local:8080", ""))
        self.assertTrue(self.server.H.origin_allowed(
            SimpleNamespace(headers={"Host":"opticraft.local:8080"})))

    def test_login_rate_limit_is_bounded_and_expires(self):
        server = self.server
        server.login_attempts.clear()
        for index in range(6):
            self.assertTrue(server.record_login_attempt("192.0.2.1", now=100.0 + index))
        self.assertFalse(server.record_login_attempt("192.0.2.1", now=106.0))
        self.assertTrue(server.record_login_attempt("192.0.2.1", now=165.0))
        server.login_attempts.clear()
        for index in range(1024):
            self.assertTrue(server.record_login_attempt(f"192.0.2.{index % 254 + 1}:{index}",
                                                        now=200.0))
        self.assertEqual(len(server.login_attempts), 1024)
        self.assertTrue(server.record_login_attempt("198.51.100.1", now=201.0))
        self.assertLessEqual(len(server.login_attempts), 1024)

    def test_controller_lease_is_exclusive_and_expires(self):
        server = self.server
        self.assertTrue(server.claim_controller("browser-one", now=100.0))
        self.assertFalse(server.claim_controller("browser-two", now=101.0))
        self.assertTrue(server.claim_controller("browser-one", now=102.0))
        self.assertTrue(server.claim_controller("browser-two",
                                                now=102.0 + server.CONTROLLER_LEASE_SECONDS + 0.1))
        self.assertFalse(server.release_controller("browser-one"))
        self.assertTrue(server.release_controller("browser-two"))
        self.assertTrue(server.claim_controller("browser-one", now=200.0))

    def test_key_state_and_release_all_are_consistent(self):
        code = self.server.KEYS["w"]
        self.server.emit_key(code, 1)
        self.assertIn(code, self.server.held)
        self.server.release()
        self.assertNotIn(code, self.server.held)
        self.assertIn((self.server.e.EV_KEY, code, 0), self.server.ui.events)

    def test_stale_browser_input_is_released(self):
        server = self.server
        code = server.KEYS["w"]
        server.emit_key(code, 1)
        server.last_input_activity -= server.INPUT_LEASE_SECONDS + 1
        self.assertTrue(server.release_if_stale())
        self.assertNotIn(code, server.held)
        self.assertIn((server.e.EV_KEY, code, 0), server.ui.events)

    def test_browser_heartbeat_prevents_stale_release(self):
        server = self.server
        code = server.KEYS["w"]
        server.emit_key(code, 1)
        server.last_input_activity -= server.INPUT_LEASE_SECONDS + 1
        server.keepalive()
        self.assertFalse(server.release_if_stale())
        self.assertIn(code, server.held)

    def test_look_delta_is_clamped(self):
        self.server.emit_look(999, -999)
        self.assertIn((self.server.e.EV_REL, self.server.e.REL_X, 120), self.server.ui.events)
        self.assertIn((self.server.e.EV_REL, self.server.e.REL_Y, -120), self.server.ui.events)

    def test_physical_keyboard_signature_avoids_wasd_only_false_positive(self):
        c = self.server.e
        partial = {c.EV_KEY: [c.KEY_W, c.KEY_A, c.KEY_S, c.KEY_D]}
        full = {c.EV_KEY: [c.KEY_W, c.KEY_A, c.KEY_S, c.KEY_D,
                           c.KEY_ENTER, c.KEY_SPACE, c.KEY_LEFTSHIFT]}
        devices = {
            "/dev/input/event0": FakeDevice("/dev/input/event0", "Controller", partial),
            "/dev/input/event1": FakeDevice("/dev/input/event1", "Keyboard", full),
        }
        self.server.list_devices = lambda: list(devices)
        self.server.InputDevice = lambda path: devices[path]
        self.assertEqual(self.server.physical_devices(), (True, False))

    def test_virtual_keyboard_is_not_detected_as_physical(self):
        c = self.server.e
        full = {c.EV_KEY: [c.KEY_W, c.KEY_A, c.KEY_S, c.KEY_D,
                           c.KEY_ENTER, c.KEY_SPACE, c.KEY_LEFTSHIFT]}
        device = FakeDevice("/dev/input/event9", self.server.VIRTUAL_NAME, full)
        self.server.list_devices = lambda: ["/dev/input/event9"]
        self.server.InputDevice = lambda path: device
        self.assertEqual(self.server.physical_devices(), (False, False))

    def test_http_controller_serves_page_and_status(self):
        from tempfile import TemporaryDirectory
        server = self.server
        server.physical_devices = lambda: (False, False)
        old_settings_file = server.SETTINGS_FILE
        with TemporaryDirectory() as tmp:
            server.SETTINGS_FILE = Path(tmp) / "settings.json"
            httpd = server.ThreadingHTTPServer(("127.0.0.1", 0), server.H)
            thread = threading.Thread(target=httpd.serve_forever, daemon=True)
            thread.start()
            try:
                conn = http.client.HTTPConnection("127.0.0.1", httpd.server_port)
                conn.request("GET", "/")
                page = conn.getresponse()
                self.assertEqual(page.status, 200)
                self.assertIn(b"OPTICRAFT", page.read())
                self.assertEqual(page.getheader("X-Frame-Options"), "DENY")
                csp = page.getheader("Content-Security-Policy")
                self.assertIn("default-src 'self'", csp)
                self.assertIn("frame-ancestors 'none'", csp)
                self.assertIn("form-action 'self'", csp)
                self.assertEqual(page.getheader("X-Content-Type-Options"), "nosniff")

                server.discover_devices = lambda: [{
                    "deviceId": server.DEVICE_ID, "name": "Living Room Pi",
                    "ip": "127.0.0.1", "port": 8080
                }]
                conn.request("GET", "/api/devices")
                devices = conn.getresponse()
                self.assertEqual(devices.status, 200)
                self.assertEqual(json.loads(devices.read())["devices"][0]["name"], "Living Room Pi")

                conn.request("GET", "/device/" + server.DEVICE_ID)
                personal_page = conn.getresponse()
                self.assertEqual(personal_page.status, 303)
                self.assertEqual(personal_page.getheader("Location"), "/settings")

                conn.request("POST", "/api/settings",
                    body=json.dumps({"name":"Living Room Pi","newPassword":"test-password-123"}),
                    headers={"Content-Type":"application/json"})
                configured = conn.getresponse()
                self.assertEqual(configured.status, 200)
                self.assertTrue(server.verify_password("test-password-123"))
                self.assertFalse(server.verify_password("wrong-password"))
                self.assertNotIn("test-password-123", server.SETTINGS_FILE.read_text())

                conn.request("GET", "/device/" + server.DEVICE_ID)
                needs_login = conn.getresponse()
                self.assertEqual(needs_login.status, 303)
                self.assertEqual(needs_login.getheader("Location"), "/login")

                conn.request("POST", "/api/login",
                    body=json.dumps({"password":"test-password-123"}),
                    headers={"Content-Type":"application/json"})
                login = conn.getresponse()
                self.assertEqual(login.status, 200)
                cookie = login.getheader("Set-Cookie").split(";",1)[0]
                auth_headers = {"Cookie":cookie}

                # A second authenticated browser must not control the same Pi concurrently.
                conn2 = http.client.HTTPConnection("127.0.0.1", httpd.server_port)
                conn2.request("POST", "/api/login",
                    body=json.dumps({"password":"test-password-123"}),
                    headers={"Content-Type":"application/json"})
                login2 = conn2.getresponse()
                self.assertEqual(login2.status, 200)
                cookie2 = login2.getheader("Set-Cookie").split(";",1)[0]
                auth_headers2 = {"Cookie":cookie2}

                conn.request("GET", "/device/" + server.DEVICE_ID, headers=auth_headers)
                personal_page = conn.getresponse()
                self.assertEqual(personal_page.status, 200)
                self.assertIn(b"OPTICRAFT", personal_page.read())

                conn.request("GET", "/api/status", headers=auth_headers)
                status = conn.getresponse()
                self.assertEqual(status.status, 200)
                self.assertTrue(json.loads(status.read())["webKeyboardEnabled"])

                conn.request("POST", "/api/input",
                    body=json.dumps({"action":"down","key":"w"}),
                    headers={**auth_headers,"Content-Type":"application/json"})
                pressed = conn.getresponse()
                self.assertEqual(pressed.status, 200)
                self.assertIn(server.KEYS["w"], server.held)

                conn2.request("POST", "/api/input",
                    body=json.dumps({"action":"down","key":"a"}),
                    headers={**auth_headers2,"Content-Type":"application/json"})
                competing = conn2.getresponse()
                self.assertEqual(competing.status, 409)
                self.assertNotIn(server.KEYS["a"], server.held)

                conn.request("POST", "/api/input",
                    body=json.dumps({"action":"heartbeat"}),
                    headers={**auth_headers,"Content-Type":"application/json"})
                heartbeat = conn.getresponse()
                self.assertEqual(heartbeat.status, 200)
                self.assertIn(server.KEYS["w"], server.held)

                conn.request("POST", "/api/input",
                    body=json.dumps({"action":"releaseAll"}),
                    headers={**auth_headers,"Content-Type":"application/json"})
                released = conn.getresponse()
                self.assertEqual(released.status, 200)
                self.assertNotIn(server.KEYS["w"], server.held)

                conn.request("POST", "/api/input",
                    body=json.dumps({"action":"down","key":"not-a-key"}),
                    headers={**auth_headers,"Content-Type":"application/json"})
                invalid = conn.getresponse()
                self.assertEqual(invalid.status, 400)
                conn.request("POST", "/api/input",
                    body=json.dumps({"action":"down","key":"w"}),
                    headers={**auth_headers,"Content-Type":"application/json"})
                self.assertEqual(conn.getresponse().status, 200)
                self.assertIn(server.KEYS["w"], server.held)

                conn.request("POST", "/api/logout", headers=auth_headers)
                logged_out = conn.getresponse()
                self.assertEqual(logged_out.status, 200)
                self.assertIn("Max-Age=0", logged_out.getheader("Set-Cookie"))
                self.assertNotIn(server.KEYS["w"], server.held)

                # Once the first controller logs out, the waiting browser can claim the lease.
                conn2.request("POST", "/api/input",
                    body=json.dumps({"action":"down","key":"a"}),
                    headers={**auth_headers2,"Content-Type":"application/json"})
                takeover = conn2.getresponse()
                self.assertEqual(takeover.status, 200)
                self.assertIn(server.KEYS["a"], server.held)
                conn2.request("POST", "/api/logout", headers=auth_headers2)
                self.assertEqual(conn2.getresponse().status, 200)
                self.assertNotIn(server.KEYS["a"], server.held)

                conn.request("GET", "/api/status", headers=auth_headers)
                self.assertEqual(conn.getresponse().status, 401)
                conn.close()
                conn2.close()
            finally:
                httpd.shutdown()
                httpd.server_close()
                thread.join(timeout=2)
                server.SETTINGS_FILE = old_settings_file

    def test_image_allows_controller_to_write_private_state(self):
        root = Path(__file__).resolve().parents[1]
        service = (root / "os/systemd/opticraft-web.service").read_text()
        stage = (root / "os/pi-gen/stage-opticraft/00-install-opticraft/00-run.sh").read_text()
        self.assertIn("ReadWritePaths=/run /var/lib/opticraft", service)
        self.assertIn('install -d "${ROOTFS_DIR}/var/lib/opticraft"', stage)
        self.assertIn('chmod 0700 "${ROOTFS_DIR}/var/lib/opticraft"', stage)

    def test_settings_writes_are_atomic_private_and_clean(self):
        from tempfile import TemporaryDirectory
        with TemporaryDirectory() as tmp:
            original = self.server.SETTINGS_FILE
            self.server.SETTINGS_FILE = Path(tmp) / "state" / "settings.json"
            try:
                self.server.save_settings({
                    "name": "Workshop Pi",
                    "passwordSalt": "abcd",
                    "passwordHash": "1234",
                })
                self.assertEqual(json.loads(self.server.SETTINGS_FILE.read_text())["name"],
                                 "Workshop Pi")
                self.assertEqual(self.server.SETTINGS_FILE.stat().st_mode & 0o777, 0o600)
                self.assertEqual(list(self.server.SETTINGS_FILE.parent.iterdir()),
                                 [self.server.SETTINGS_FILE])
            finally:
                self.server.SETTINGS_FILE = original

    def test_device_identity_is_persisted_and_rejects_corruption(self):
        from tempfile import TemporaryDirectory
        with TemporaryDirectory() as tmp:
            identity_file = Path(tmp) / "state" / "device-id"
            first = self.server.load_or_create_device_id(identity_file)
            second = self.server.load_or_create_device_id(identity_file)
            self.assertEqual(first, second)
            self.assertEqual(str(__import__("uuid").UUID(first)), first)
            self.assertEqual(identity_file.stat().st_mode & 0o777, 0o600)
            identity_file.write_text("not-a-uuid\n")
            with self.assertRaises(RuntimeError):
                self.server.load_or_create_device_id(identity_file)

    def test_discovery_replies_require_valid_private_lan_device_data(self):
        server = self.server
        nonce = "test-nonce"
        reply = {
            "magic": server.DISCOVERY_MAGIC,
            "nonce": nonce,
            "deviceId": "12345678-1234-4234-8234-123456789abc",
            "name": "Workshop Pi",
            "port": 8080,
        }
        self.assertTrue(server.valid_discovery_reply(reply, "192.168.1.20", nonce))
        self.assertFalse(server.valid_discovery_reply(reply, "8.8.8.8", nonce))
        self.assertFalse(server.valid_discovery_reply(reply, "192.168.1.20", "wrong-nonce"))
        self.assertFalse(server.valid_discovery_reply({**reply, "deviceId": "../../etc/passwd"}, "192.168.1.20", nonce))
        self.assertFalse(server.valid_discovery_reply({**reply, "port": 70000}, "192.168.1.20", nonce))
        self.assertFalse(server.valid_discovery_reply({**reply, "port": True}, "192.168.1.20", nonce))
        self.assertFalse(server.valid_discovery_reply({**reply, "name": "x" * 33}, "192.168.1.20", nonce))
        self.assertFalse(server.valid_discovery_reply({**reply, "name": ""}, "192.168.1.20", nonce))

    def test_password_change_revokes_other_browser_sessions(self):
        from tempfile import TemporaryDirectory
        server = self.server
        server.physical_devices = lambda: (False, False)
        old_settings_file = server.SETTINGS_FILE
        with TemporaryDirectory() as tmp:
            server.SETTINGS_FILE = Path(tmp) / "settings.json"
            salt = b"controller-test-salt"
            server.save_settings({
                "name":"Test Pi","passwordSalt":salt.hex(),
                "passwordHash":server.password_hash("old-password-123",salt)
            })
            current_token = "current-browser-session"
            other_token = "other-browser-session"
            with server.auth_lock:
                server.sessions[current_token] = server.time.time() + server.SESSION_TTL
                server.sessions[other_token] = server.time.time() + server.SESSION_TTL
            httpd = server.ThreadingHTTPServer(("127.0.0.1", 0), server.H)
            thread = threading.Thread(target=httpd.serve_forever, daemon=True)
            thread.start()
            try:
                conn = http.client.HTTPConnection("127.0.0.1", httpd.server_port)
                conn.request("POST", "/api/settings",
                    body=json.dumps({"name":"Test Pi","newPassword":"new-password-456"}),
                    headers={"Cookie":"opticraft_session="+current_token,
                             "Content-Type":"application/json"})
                changed = conn.getresponse()
                self.assertEqual(changed.status, 200)
                changed.read()
                with server.auth_lock:
                    self.assertIn(current_token, server.sessions)
                    self.assertNotIn(other_token, server.sessions)
                conn.request("GET", "/api/status",
                    headers={"Cookie":"opticraft_session="+current_token})
                self.assertEqual(conn.getresponse().status, 200)
                conn.request("GET", "/api/status",
                    headers={"Cookie":"opticraft_session="+other_token})
                self.assertEqual(conn.getresponse().status, 401)
                self.assertTrue(server.verify_password("new-password-456"))
                self.assertFalse(server.verify_password("old-password-123"))
                conn.close()
            finally:
                httpd.shutdown()
                httpd.server_close()
                thread.join(timeout=2)
                with server.auth_lock:
                    server.sessions.pop(current_token,None)
                    server.sessions.pop(other_token,None)
                server.SETTINGS_FILE = old_settings_file

    def test_controller_rejects_cross_origin_state_changes(self):
        from tempfile import TemporaryDirectory
        server = self.server
        old_settings_file = server.SETTINGS_FILE
        with TemporaryDirectory() as tmp:
            server.SETTINGS_FILE = Path(tmp) / "settings.json"
            httpd = server.ThreadingHTTPServer(("127.0.0.1", 0), server.H)
            thread = threading.Thread(target=httpd.serve_forever, daemon=True)
            thread.start()
            try:
                conn = http.client.HTTPConnection("127.0.0.1", httpd.server_port)
                conn.request("POST", "/api/settings",
                    body=json.dumps({"name":"Blocked Pi","newPassword":"safe-password-123"}),
                    headers={"Host":"127.0.0.1:"+str(httpd.server_port),
                             "Origin":"http://attacker.example",
                             "Content-Type":"application/json"})
                response = conn.getresponse()
                self.assertEqual(response.status, 403)
                self.assertFalse(server.SETTINGS_FILE.exists())
                conn.close()
            finally:
                httpd.shutdown()
                httpd.server_close()
                thread.join(timeout=2)
                server.SETTINGS_FILE = old_settings_file

    def test_controller_page_has_single_brand_header(self):
        root = Path(__file__).resolve().parents[1]
        page = (root / "os/control/index.html").read_text()
        self.assertEqual(page.count("OPTICRAFT · CONTROLLER"), 1)

    def test_login_rejects_external_redirect_targets(self):
        root = Path(__file__).resolve().parents[1]
        login = (root / "os/control/login.html").read_text()
        self.assertIn("next==='/settings'", login)
        self.assertIn(r"/^\/device\/[0-9a-f-]{36}$/i", login)
        self.assertNotIn("next.startsWith('/')", login)

    def test_pi_image_enforces_vc4_kms_boot_overlay(self):
        root = Path(__file__).resolve().parents[1]
        stage = (root / "os/pi-gen/stage-opticraft/00-install-opticraft/00-run.sh").read_text()
        self.assertIn("boot/firmware/config.txt", stage)
        self.assertIn("dtoverlay=vc4-kms-v3d", stage)
    def test_pi_image_enables_imager_first_boot_customisation(self):
        root = Path(__file__).resolve().parents[1]
        config = (root / "os/pi-gen/config").read_text()
        self.assertIn('ENABLE_CLOUD_INIT="1"', config)
        self.assertIn('TARGET_HOSTNAME="opticraft"', config)

    def test_pi_game_service_uses_headless_kmsdrm_boot(self):
        root = Path(__file__).resolve().parents[1]
        service = (root / "os/systemd/opticraft-game.service").read_text()
        cmake = (root / "cmake/pi1.cmake").read_text()
        stage = (root / "os/pi-gen/stage-opticraft/00-install-opticraft/00-run-chroot.sh").read_text()
        self.assertIn("WantedBy=multi-user.target", service)
        self.assertIn("Environment=SDL_VIDEODRIVER=kmsdrm", service)
        self.assertIn("ConditionPathExists=/opt/opticraft/bin/assets/terrain.png", service)
        self.assertNotIn("graphical.target", service)
        self.assertIn("set(SDL_KMSDRM ON", cmake)
        self.assertIn("set(SDL_RPI OFF", cmake)
        self.assertNotIn("set(SDL_RPI ON", cmake)
        self.assertIn("set(SDL_X11 OFF", cmake)
        self.assertIn("set(SDL_WAYLAND OFF", cmake)
        self.assertIn("set(SDL_ALSA ON", cmake)
        self.assertIn("libegl1 libgles2 libdrm2 libgbm1", stage)
        self.assertIn("libasound2t64", stage)
        self.assertIn("avahi-daemon", stage)
        self.assertIn("systemctl enable avahi-daemon.service", stage)

    def test_http_input_refuses_to_override_physical_keyboard(self):
        from tempfile import TemporaryDirectory
        server = self.server
        server.physical_devices = lambda: (True, False)
        old_settings_file = server.SETTINGS_FILE
        with TemporaryDirectory() as tmp:
            server.SETTINGS_FILE = Path(tmp) / "settings.json"
            salt = b"controller-test-salt"
            server.save_settings({
                "name":"Test Pi","passwordSalt":salt.hex(),
                "passwordHash":server.password_hash("test-password-123",salt)
            })
            token = "controller-test-session"
            server.sessions[token] = server.time.time() + server.SESSION_TTL
            httpd = server.ThreadingHTTPServer(("127.0.0.1", 0), server.H)
            thread = threading.Thread(target=httpd.serve_forever, daemon=True)
            thread.start()
            try:
                conn = http.client.HTTPConnection("127.0.0.1", httpd.server_port)
                auth = {"Cookie":"opticraft_session="+token}
                conn.request("POST", "/api/input",
                    body=json.dumps({"action":"down","key":"w"}),
                    headers={**auth,"Content-Type":"application/json"})
                response = conn.getresponse()
                self.assertEqual(response.status, 409)
                self.assertNotIn(server.KEYS["w"], server.held)

                server.physical_devices = lambda: (False, False)
                server.emit_key(server.KEYS["w"], 1)
                server.physical_devices = lambda: (True, False)
                conn.request("POST", "/api/input",
                    body=json.dumps({"action":"heartbeat"}),
                    headers={**auth,"Content-Type":"application/json"})
                heartbeat = conn.getresponse()
                self.assertEqual(heartbeat.status, 200)
                self.assertNotIn(server.KEYS["w"], server.held)
                conn.close()
            finally:
                httpd.shutdown()
                httpd.server_close()
                thread.join(timeout=2)
                server.sessions.pop(token,None)
                server.SETTINGS_FILE = old_settings_file


    def test_cloud_agent_bridge_requires_secret_loopback_and_monotonic_sequence(self):
        from tempfile import TemporaryDirectory
        server = self.server
        old_file = server.AGENT_CREDENTIAL_FILE
        old_emit = server.emit_key
        old_release = server.release
        old_physical = server.physical_devices
        old_session = server.agent_session_id
        old_sequence = server.agent_last_sequence
        old_controller = server.controller_token
        old_lease = server.controller_lease_until
        events = []
        with TemporaryDirectory() as tmp:
            try:
                server.AGENT_CREDENTIAL_FILE = Path(tmp) / "credential"
                server.AGENT_CREDENTIAL_FILE.write_text("device-secret")
                server.AGENT_CREDENTIAL_FILE.chmod(0o600)
                server.emit_key = lambda code, value: events.append((code, value))
                server.release = lambda: events.append(("release", 0))
                server.physical_devices = lambda: (False, False)
                server.agent_session_id = None
                server.agent_last_sequence = 0
                server.controller_token = None
                server.controller_lease_until = 0
                sid = "12345678-1234-4234-8234-123456789abc"
                command = {"action": "down", "key": "w"}
                self.assertEqual(server.apply_agent_input(sid, 1, command,
                    "127.0.0.1", "wrong-secret")[0], 401)
                server.AGENT_CREDENTIAL_FILE.chmod(0o644)
                self.assertEqual(server.apply_agent_input(sid, 1, command,
                    "127.0.0.1", "device-secret")[0], 503)
                server.AGENT_CREDENTIAL_FILE.chmod(0o600)
                self.assertEqual(server.apply_agent_input(sid, 1, command,
                    "8.8.8.8", "device-secret")[0], 403)
                self.assertEqual(server.apply_agent_input(sid, 1, command,
                    "127.0.0.1", "device-secret")[0], 200)
                self.assertEqual(events[-1], (server.KEYS["w"], 1))
                self.assertEqual(server.apply_agent_input(sid, 1, command,
                    "127.0.0.1", "device-secret")[0], 409)
                self.assertEqual(server.apply_agent_input(sid, 2,
                    {"action": "releaseAll"}, "127.0.0.1", "device-secret")[0], 200)
                self.assertIsNone(server.controller_token)
                self.assertEqual(server.apply_agent_input(sid, 3,
                    {"action": "look", "dx": 10000, "dy": 0},
                    "127.0.0.1", "device-secret")[0], 400)
            finally:
                server.AGENT_CREDENTIAL_FILE = old_file
                server.emit_key = old_emit
                server.release = old_release
                server.physical_devices = old_physical
                server.agent_session_id = old_session
                server.agent_last_sequence = old_sequence
                server.controller_token = old_controller
                server.controller_lease_until = old_lease


    def test_pi_image_installs_outbound_agent_and_enrollment_tool(self):
        root = Path(__file__).resolve().parents[1]
        build = (root / "os/build-image.sh").read_text()
        stage = (root / "os/pi-gen/stage-opticraft/00-install-opticraft/00-run.sh").read_text()
        chroot = (root / "os/pi-gen/stage-opticraft/00-install-opticraft/00-run-chroot.sh").read_text()
        service = (root / "os/systemd/opticraft-agent.service").read_text()
        self.assertIn('python3-websockets', chroot)
        self.assertIn('files/pi_agent.py', build)
        self.assertIn('files/enroll_pi.py', build)
        self.assertIn('opticraft-agent.service', build)
        self.assertIn('platform/pi_agent.py', stage)
        self.assertIn('platform/enroll_pi.py', stage)
        self.assertIn('ConditionPathExists=/var/lib/opticraft/device-credential', service)
        self.assertIn('OPTICRAFT_PLATFORM_WSS_URL', (root / "platform/pi_agent.py").read_text())


    def test_pi_os_image_stages_only_complete_armv6_packages(self):
        root = Path(__file__).resolve().parents[1]
        helper = root / "os/stage-pi1-artifact.sh"
        self.assertTrue(helper.is_file())
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            artifact = base / "artifact"
            (artifact / "bin").mkdir(parents=True)
            (artifact / "bin/assets").mkdir()
            (artifact / "bin/resources").mkdir()
            game = artifact / "bin/OptiCraft"
            game.write_bytes(b"fixture-game-binary")
            game.chmod(0o755)
            required_assets = (
                "terrain.png", "font/default.png", "font/alternate.png",
                "gui/gui.png", "gui/icons.png", "gui/items.png", "gui/background.png",
                "gui/inventory.png", "gui/crafting.png", "gui/furnace.png",
                "gui/container.png", "gui/trap.png", "gui/alchemy.png", "gui/enchant.png",
                "gui/allitems.png", "title/mojang.png", "title/mclogo.png",
                "title/splashes.txt",
                *(f"title/bg/panorama{i}.png" for i in range(6)),
                "terrain/sun.png", "terrain/moon_phases.png",
                "environment/clouds.png", "environment/rain.png", "environment/snow.png",
                "misc/tunnel.png", "misc/pumpkinblur.png", "misc/vignette.png",
                "item/xporb.png", "item/chest.png", "item/largechest.png", "item/arrows.png",
                "mob/char.png", "armor/power.png", "achievement/bg.png",
                "legacy/title.png", "legacy/panorama.png", "legacy/logo1.png",
                "legacy/logo2.png", "legacy/scroll_down.png", "legacy/pointer_panel.png",
                "legacy/tick.png", "legacy/tickbox.png", "legacy/tickbox_hovered.png",
                "cursor.png",
            )
            for asset in required_assets:
                target = artifact / "bin/assets" / asset
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(
                    b"authorized-test-fixture" if asset == "terrain.png" else b"fixture-asset"
                )
            (artifact / "bin/resources/example.ogg").write_bytes(b"fixture-ogg-audio")
            (artifact / "RUNTIME-STATUS.txt").write_text("READY_FOR_HARDWARE_TEST\n")
            (artifact / "MISSING-ASSETS.txt").write_text("")

            def write_sums(package):
                entries = []
                for item in sorted((package / "bin").rglob("*")):
                    if item.is_file():
                        digest = hashlib.sha256(item.read_bytes()).hexdigest()
                        entries.append(f"{digest}  {item.relative_to(package).as_posix()}\n")
                (package / "SHA256SUMS").write_text("".join(entries))

            write_sums(artifact)
            destination = base / "ready-repo"
            result = subprocess.run(
                ["bash", str(helper), str(artifact), str(destination)],
                capture_output=True, text=True, check=True
            )
            self.assertTrue((destination / "bin/pi1/OptiCraft").is_file())
            self.assertEqual(
                (destination / "data/assets/terrain.png").read_bytes(),
                b"authorized-test-fixture"
            )
            self.assertEqual(
                (destination / "data/resources/example.ogg").read_bytes(),
                b"fixture-ogg-audio"
            )
            self.assertIn("Staged game binary", result.stdout)

            tampered = base / "tampered"
            shutil.copytree(artifact, tampered)
            (tampered / "bin/assets/terrain.png").write_bytes(b"tampered-fixture")
            rejected = subprocess.run(
                ["bash", str(helper), str(tampered), str(base / "tampered-repo")],
                capture_output=True, text=True
            )
            self.assertEqual(rejected.returncode, 4)
            self.assertIn("checksum verification failed", rejected.stderr)

            incomplete = base / "incomplete"
            (incomplete / "bin").mkdir(parents=True)
            bad_game = incomplete / "bin/OptiCraft"
            bad_game.write_bytes(b"fixture-game-binary")
            bad_game.chmod(0o755)
            (incomplete / "RUNTIME-STATUS.txt").write_text("INCOMPLETE_MISSING_ASSETS\n")
            write_sums(incomplete)
            controller_only = base / "controller-only"
            result = subprocess.run(
                ["bash", str(helper), str(incomplete), str(controller_only)],
                capture_output=True, text=True, check=True
            )
            self.assertFalse((controller_only / "bin/pi1/OptiCraft").exists())
            self.assertIn("controller-only image", result.stdout)

            inconsistent = base / "inconsistent"
            (inconsistent / "bin").mkdir(parents=True)
            bad_ready_game = inconsistent / "bin/OptiCraft"
            bad_ready_game.write_bytes(b"fixture-game-binary")
            bad_ready_game.chmod(0o755)
            (inconsistent / "RUNTIME-STATUS.txt").write_text("READY_FOR_HARDWARE_TEST\n")
            write_sums(inconsistent)
            failed = subprocess.run(
                ["bash", str(helper), str(inconsistent), str(base / "invalid-repo")],
                capture_output=True, text=True
            )
            self.assertEqual(failed.returncode, 3, failed.stderr)
            self.assertFalse((base / "invalid-repo/bin/pi1/OptiCraft").exists())


    def test_game_status_rejects_stale_or_reused_pid_files(self):
        server = self.server
        old_pid_file = server.GAME_PID_FILE
        old_executable = server.GAME_EXECUTABLE
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            game = base / "OptiCraft"
            other = base / "other-process"
            game.write_bytes(b"game")
            other.write_bytes(b"other")
            proc_root = base / "proc"
            proc_entry = proc_root / "4242"
            proc_entry.mkdir(parents=True)
            exe_link = proc_entry / "exe"
            exe_link.symlink_to(game)
            try:
                server.GAME_EXECUTABLE = game
                self.assertTrue(server.process_is_game(4242, proc_root))
                exe_link.unlink()
                exe_link.symlink_to(other)
                self.assertFalse(server.process_is_game(4242, proc_root))
                exe_link.unlink()
                self.assertFalse(server.process_is_game(4242, proc_root))

                server.GAME_PID_FILE = base / "game.pid"
                server.GAME_PID_FILE.write_text(str(os.getpid()))
                self.assertFalse(server.running())
                server.GAME_PID_FILE.write_text("1")
                self.assertFalse(server.running())
            finally:
                server.GAME_PID_FILE = old_pid_file
                server.GAME_EXECUTABLE = old_executable


    def test_public_ci_excludes_game_assets_without_redistribution_authorization(self):
        root = Path(__file__).resolve().parents[1]
        workflow = (root / ".github/workflows/pi1-build.yml").read_text()
        self.assertIn("OPTICRAFT_ASSET_REDISTRIBUTION_ALLOWED", workflow)
        self.assertIn('OPTICRAFT_ASSET_ROOT="$RUNNER_TEMP/opticraft-empty-assets"', workflow)
        self.assertIn('      - "data/**"', workflow)
        self.assertIn("Game assets are excluded from public CI artifacts", workflow)


if __name__ == "__main__":
    unittest.main()
