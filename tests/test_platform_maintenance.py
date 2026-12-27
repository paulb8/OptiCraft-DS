import os
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class DatabaseMaintenanceTests(unittest.TestCase):
    def test_online_backup_verify_and_restore_to_new_file(self):
        root = Path(__file__).resolve().parents[1]
        utility = root / "platform/db_maintenance.py"
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "source.sqlite3"
            backup = base / "private" / "backup.sqlite3"
            restored = base / "restore" / "restored.sqlite3"

            with sqlite3.connect(source) as db:
                db.execute("PRAGMA journal_mode=WAL")
                db.execute("CREATE TABLE sample (id INTEGER PRIMARY KEY, value TEXT NOT NULL)")
                db.execute("INSERT INTO sample(value) VALUES (?)", ("persistent-record",))

            subprocess.run(
                [sys.executable, str(utility), "backup", str(source), str(backup)],
                check=True, capture_output=True, text=True
            )
            subprocess.run(
                [sys.executable, str(utility), "verify", str(backup)],
                check=True, capture_output=True, text=True
            )
            subprocess.run(
                [sys.executable, str(utility), "restore", str(backup), str(restored)],
                check=True, capture_output=True, text=True
            )

            with sqlite3.connect(restored) as db:
                row = db.execute("SELECT value FROM sample WHERE id=1").fetchone()
            self.assertEqual(row[0], "persistent-record")
            self.assertEqual(backup.stat().st_mode & 0o777, 0o600)
            self.assertEqual(restored.stat().st_mode & 0o777, 0o600)
            self.assertEqual(backup.parent.stat().st_mode & 0o777, 0o700)
            self.assertEqual(restored.parent.stat().st_mode & 0o777, 0o700)

            refused = subprocess.run(
                [sys.executable, str(utility), "restore", str(backup), str(restored)],
                capture_output=True, text=True
            )
            self.assertNotEqual(refused.returncode, 0)
            self.assertIn("destination already exists", refused.stderr)

    def test_backup_refuses_symbolic_link_source(self):
        root = Path(__file__).resolve().parents[1]
        utility = root / "platform/db_maintenance.py"
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            real = base / "real.sqlite3"
            with sqlite3.connect(real) as db:
                db.execute("CREATE TABLE sample (id INTEGER)")
            link = base / "link.sqlite3"
            link.symlink_to(real)
            result = subprocess.run(
                [sys.executable, str(utility), "backup", str(link), str(base / "backup.sqlite3")],
                capture_output=True, text=True
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("missing or unsafe", result.stderr)


    def test_railway_startup_refuses_wildcard_proxy_trust(self):
        root = Path(__file__).resolve().parents[1]
        start = root / "platform/start.sh"
        base_env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"),
                    "RAILWAY_PUBLIC_DOMAIN": "example.invalid"}
        for forwarded in (None, "*", "10.0.0.1,*"):
            env = dict(base_env)
            if forwarded is not None:
                env["OPTICRAFT_FORWARDED_ALLOW_IPS"] = forwarded
            result = subprocess.run(
                ["sh", str(start)], env=env, capture_output=True, text=True
            )
            self.assertEqual(result.returncode, 78)
            self.assertIn("wildcard proxy trust is refused", result.stderr)


if __name__ == "__main__":
    unittest.main()
