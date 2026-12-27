import sqlite3
import tempfile
import unittest
import uuid
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "platform"))
from store import PlatformError, PlatformStore


class Clock:
    def __init__(self):
        self.value = 1_800_000_000.0

    def __call__(self):
        return self.value

    def advance(self, seconds):
        self.value += seconds


class PlatformStoreTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.clock = Clock()
        self.store = PlatformStore(Path(self.tmp.name) / "platform.sqlite3", self.clock)
        self.alice = self.store.create_account("alice@example.test", "a-long-test-password")
        self.bob = self.store.create_account("bob@example.test", "another-long-password")
        self.device_id = str(uuid.uuid4())

    def tearDown(self):
        self.tmp.cleanup()

    def enroll(self, account=None, device_id=None, name="Living Room Pi"):
        code = self.store.create_enrollment(account or self.alice)
        credential = self.store.claim_device(code, device_id or self.device_id, name)
        return credential

    def test_database_file_and_directory_are_private(self):
        database = Path(self.store.database)
        self.assertEqual(database.stat().st_mode & 0o777, 0o600)
        self.assertEqual(database.parent.stat().st_mode & 0o777, 0o700)

    def test_passwords_are_hashed_and_account_authentication_works(self):
        self.assertEqual(self.store.authenticate("ALICE@example.test", "a-long-test-password"), self.alice)
        with self.assertRaises(PlatformError):
            self.store.authenticate("alice@example.test", "wrong-password")
        with sqlite3.connect(self.store.database) as db:
            stored = db.execute("SELECT password_hash FROM accounts WHERE id=?", (self.alice,)).fetchone()[0]
        self.assertNotEqual(stored, "a-long-test-password")
        self.assertEqual(len(stored), 64)

    def test_account_registration_rejects_malformed_email(self):
        for email in ("", "@", "person@", "person@.example", "person@example.", "has space@example.test"):
            with self.assertRaises(PlatformError):
                self.store.create_account(email, "another-long-password")

    def test_browser_sessions_expire_and_can_be_revoked(self):
        token = self.store.create_browser_session(self.alice)
        self.assertEqual(self.store.account_for_session(token), self.alice)
        self.store.revoke_browser_session(token)
        with self.assertRaises(PlatformError):
            self.store.account_for_session(token)
        token = self.store.create_browser_session(self.alice)
        self.clock.advance(12 * 60 * 60 + 1)
        with self.assertRaises(PlatformError):
            self.store.account_for_session(token)

    def test_enrollment_is_single_use_and_binds_device_to_account(self):
        code = self.store.create_enrollment(self.alice)
        credential = self.store.claim_device(code, self.device_id, "Living Room Pi")
        self.assertTrue(self.store.authenticate_device(self.device_id, credential))
        with self.assertRaises(PlatformError):
            self.store.claim_device(code, str(uuid.uuid4()), "Second Pi")
        with self.assertRaises(PlatformError):
            self.store.claim_device(self.store.create_enrollment(self.bob), self.device_id, "Stolen Pi")

    def test_enrollment_expires_and_device_credentials_are_not_stored_raw(self):
        code = self.store.create_enrollment(self.alice)
        self.clock.advance(10 * 60 + 1)
        with self.assertRaises(PlatformError):
            self.store.claim_device(code, self.device_id, "Pi")
        credential = self.enroll()
        with sqlite3.connect(self.store.database) as db:
            stored = db.execute("SELECT credential_hash FROM devices WHERE id=?", (self.device_id,)).fetchone()[0]
        self.assertNotEqual(stored, credential)
        self.assertEqual(len(stored), 64)

    def test_account_isolation_for_list_rename_and_revoke(self):
        self.enroll()
        with self.assertRaises(PlatformError):
            self.store.rename_device(self.bob, self.device_id, "Renamed")
        self.assertEqual(self.store.list_devices(self.alice)[0]["name"], "Living Room Pi")
        self.assertEqual(self.store.list_devices(self.bob), [])
        with self.assertRaises(PlatformError):
            self.store.revoke_device(self.bob, self.device_id)
        self.store.rename_device(self.alice, self.device_id, "Bedroom Pi")
        self.assertEqual(self.store.list_devices(self.alice)[0]["name"], "Bedroom Pi")
        self.store.revoke_device(self.alice, self.device_id)
        self.assertEqual(self.store.list_devices(self.alice), [])
        self.assertFalse(self.store.authenticate_device(self.device_id, "anything"))

    def test_presence_expires_and_disconnect_revokes_controller_sessions(self):
        credential = self.enroll()
        self.assertTrue(self.store.heartbeat(self.device_id, credential, True))
        self.assertTrue(self.store.list_devices(self.alice)[0]["connected"])
        self.clock.advance(31)
        self.assertFalse(self.store.list_devices(self.alice)[0]["connected"])
        session_id, controller_token = self.store.create_controller_session(self.alice, self.device_id)
        self.assertTrue(self.store.authorize_controller(session_id, controller_token, self.device_id))
        self.assertTrue(self.store.disconnect_device(self.device_id, credential))
        self.assertFalse(self.store.authorize_controller(session_id, controller_token, self.device_id))

    def test_controller_session_is_scoped_to_account_and_device_and_replaced(self):
        self.enroll()
        other_id = str(uuid.uuid4())
        other_credential = self.enroll(device_id=other_id, name="Office Pi")
        first_id, first_token = self.store.create_controller_session(self.alice, self.device_id)
        self.assertTrue(self.store.authorize_controller(first_id, first_token, self.device_id))
        self.assertFalse(self.store.authorize_controller(first_id, first_token, other_id))
        with self.assertRaises(PlatformError):
            self.store.create_controller_session(self.bob, self.device_id)
        second_id, second_token = self.store.create_controller_session(self.alice, self.device_id)
        self.assertFalse(self.store.authorize_controller(first_id, first_token, self.device_id))
        self.assertTrue(self.store.authorize_controller(second_id, second_token, self.device_id))
        self.assertTrue(self.store.authenticate_device(other_id, other_credential))

    def test_device_rename_and_name_validation(self):
        self.enroll()
        for name in ("", " " * 4, "x" * 33, "bad\nname"):
            with self.assertRaises(PlatformError):
                self.store.rename_device(self.alice, self.device_id, name)

    def test_account_wide_session_revocation(self):
        self.enroll()
        browser = self.store.create_browser_session(self.alice)
        controller_id, controller_token = self.store.create_controller_session(self.alice, self.device_id)
        self.store.revoke_all_account_sessions(self.alice)
        with self.assertRaises(PlatformError):
            self.store.account_for_session(browser)
        self.assertFalse(self.store.authorize_controller(controller_id, controller_token, self.device_id))


if __name__ == "__main__":
    unittest.main()
