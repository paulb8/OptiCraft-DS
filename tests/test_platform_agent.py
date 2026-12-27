import json
import os
import stat
import sys
import tempfile
import unittest
import uuid
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "platform"))
import pi_agent


class PiAgentSecurityTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.identity = self.root / "device-id"
        self.credential = self.root / "device-credential"
        self.device_id = str(uuid.uuid4())
        self.identity.write_text(self.device_id + "\\n", encoding="ascii")
        self.credential.write_text("c" * 64 + "\\n", encoding="ascii")
        self.identity.chmod(0o600)
        self.credential.chmod(0o600)

    def tearDown(self):
        self.tmp.cleanup()

    def test_load_identity_accepts_private_canonical_identity(self):
        with patch.object(pi_agent, "DEVICE_ID_FILE", self.identity), patch.object(
            pi_agent, "CREDENTIAL_FILE", self.credential
        ):
            self.assertEqual(pi_agent.load_identity(), (self.device_id, "c" * 64))

    def test_load_identity_rejects_publicly_readable_credential(self):
        self.credential.chmod(0o644)
        with patch.object(pi_agent, "DEVICE_ID_FILE", self.identity), patch.object(
            pi_agent, "CREDENTIAL_FILE", self.credential
        ):
            with self.assertRaisesRegex(RuntimeError, "permissions"):
                pi_agent.load_identity()

    def test_load_identity_rejects_symlinked_credential(self):
        linked = self.root / "linked-credential"
        linked.symlink_to(self.credential)
        with patch.object(pi_agent, "DEVICE_ID_FILE", self.identity), patch.object(
            pi_agent, "CREDENTIAL_FILE", linked
        ):
            with self.assertRaisesRegex(RuntimeError, "symbolic links"):
                pi_agent.load_identity()

    def test_load_identity_rejects_noncanonical_device_id(self):
        self.identity.write_text(self.device_id.upper(), encoding="ascii")
        with patch.object(pi_agent, "DEVICE_ID_FILE", self.identity), patch.object(
            pi_agent, "CREDENTIAL_FILE", self.credential
        ):
            with self.assertRaisesRegex(RuntimeError, "identity is invalid"):
                pi_agent.load_identity()

    def test_local_bridge_url_must_be_loopback_http_on_port_8080(self):
        for url in (
            "http://127.0.0.1:8080/internal/agent-input",
            "http://[::1]:8080/internal/agent-input",
        ):
            self.assertEqual(pi_agent.validate_local_agent_url(url), url)

    def test_local_bridge_url_rejects_remote_or_ambiguous_destinations(self):
        for url in (
            "https://127.0.0.1:8080/internal/agent-input",
            "http://example.com:8080/internal/agent-input",
            "http://localhost:8080/internal/agent-input",
            "http://127.0.0.1:80/internal/agent-input",
            "http://127.0.0.1:8080/other",
            "http://user:pass@127.0.0.1:8080/internal/agent-input",
            "http://127.0.0.1:8080/internal/agent-input?next=https://evil.test",
            "http://127.0.0.1:8080/internal/agent-input#fragment",
        ):
            with self.subTest(url=url), self.assertRaises(RuntimeError):
                pi_agent.validate_local_agent_url(url)

    def test_post_local_never_sends_credential_to_untrusted_url(self):
        with patch.object(pi_agent, "LOCAL_URL", "http://example.com:8080/internal/agent-input"), patch(
            "pi_agent.urllib.request.urlopen"
        ) as open_url:
            with self.assertRaises(RuntimeError):
                pi_agent.post_local("c" * 64, str(uuid.uuid4()), 1, {"action": "heartbeat"})
            open_url.assert_not_called()


if __name__ == "__main__":
    unittest.main()
