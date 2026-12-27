"""Transactional storage and authorization primitives for the OptiCraft cloud platform.

This module deliberately contains no HTTP server or network listener. Deployments
must put an HTTPS/WSS edge in front of the API and use this store only server-side.
"""
from __future__ import annotations

import hashlib
import hmac
import os
import secrets
import sqlite3
import time
import uuid
from contextlib import contextmanager
from pathlib import Path
from typing import Iterator

PASSWORD_ITERATIONS = 310_000
BROWSER_SESSION_TTL = 12 * 60 * 60
ENROLLMENT_TTL = 10 * 60
DEVICE_STALE_AFTER = 30
CONTROLLER_SESSION_TTL = 60 * 60
MAX_DEVICE_NAME = 32


class PlatformError(Exception):
    """An expected authorization, validation, or state error."""


class PlatformStore:
    """SQLite-backed account, enrollment, device, and controller-session store."""

    def __init__(self, database: str | Path, clock=time.time):
        self.database = str(database)
        self.clock = clock
        if self.database != ":memory:":
            database_path = Path(self.database)
            database_path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
            if database_path.parent != Path("."):
                os.chmod(database_path.parent, 0o700)
            if database_path.is_symlink():
                raise RuntimeError("platform database must not be a symbolic link")
            if database_path.exists():
                os.chmod(database_path, 0o600)
            else:
                flags = os.O_CREAT | os.O_EXCL | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0)
                fd = os.open(str(database_path), flags, 0o600)
                os.close(fd)
        self._initialize()

    def _connect(self):
        db = sqlite3.connect(self.database, timeout=10, isolation_level=None)
        db.row_factory = sqlite3.Row
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("PRAGMA busy_timeout=10000")
        if self.database != ":memory:":
            db.execute("PRAGMA journal_mode=WAL")
        return db

    @contextmanager
    def _connection(self) -> Iterator[sqlite3.Connection]:
        db = self._connect()
        try:
            yield db
        finally:
            db.close()

    @contextmanager
    def _transaction(self) -> Iterator[sqlite3.Connection]:
        db = self._connect()
        try:
            db.execute("BEGIN IMMEDIATE")
            yield db
            db.commit()
        except Exception:
            db.rollback()
            raise
        finally:
            db.close()

    @staticmethod
    def _digest(token: str) -> str:
        return hashlib.sha256(token.encode("utf-8")).hexdigest()

    @staticmethod
    def _password(password: str, salt: bytes) -> str:
        return hashlib.pbkdf2_hmac(
            "sha256", password.encode("utf-8"), salt, PASSWORD_ITERATIONS
        ).hex()

    @staticmethod
    def _validate_name(name: str) -> str:
        if not isinstance(name, str):
            raise PlatformError("device name must be text")
        name = name.strip()
        if not 1 <= len(name) <= MAX_DEVICE_NAME or any(ord(c) < 32 for c in name):
            raise PlatformError("device name must be 1–32 printable characters")
        return name

    def _initialize(self):
        with self._connection() as db:
            db.executescript("""
                CREATE TABLE IF NOT EXISTS accounts (
                    id TEXT PRIMARY KEY,
                    email TEXT NOT NULL UNIQUE COLLATE NOCASE,
                    password_salt BLOB NOT NULL,
                    password_hash TEXT NOT NULL,
                    created_at REAL NOT NULL
                );
                CREATE TABLE IF NOT EXISTS browser_sessions (
                    token_hash TEXT PRIMARY KEY,
                    account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    expires_at REAL NOT NULL,
                    created_at REAL NOT NULL
                );
                CREATE INDEX IF NOT EXISTS browser_sessions_account
                    ON browser_sessions(account_id);
                CREATE TABLE IF NOT EXISTS enrollments (
                    code_hash TEXT PRIMARY KEY,
                    account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    expires_at REAL NOT NULL,
                    created_at REAL NOT NULL
                );
                CREATE INDEX IF NOT EXISTS enrollments_expiry ON enrollments(expires_at);
                CREATE TABLE IF NOT EXISTS devices (
                    id TEXT PRIMARY KEY,
                    account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    name TEXT NOT NULL,
                    credential_hash TEXT NOT NULL UNIQUE,
                    connected INTEGER NOT NULL DEFAULT 0,
                    last_seen REAL,
                    created_at REAL NOT NULL
                );
                CREATE INDEX IF NOT EXISTS devices_account ON devices(account_id);
                CREATE TABLE IF NOT EXISTS controller_sessions (
                    id TEXT PRIMARY KEY,
                    token_hash TEXT NOT NULL UNIQUE,
                    device_id TEXT NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
                    account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    expires_at REAL NOT NULL,
                    created_at REAL NOT NULL
                );
                CREATE INDEX IF NOT EXISTS controller_sessions_device
                    ON controller_sessions(device_id);
            """)

    def create_account(self, email: str, password: str) -> str:
        if not isinstance(email, str) or len(email) > 254:
            raise PlatformError("a valid email address is required")
        email = email.strip().lower()
        local, separator, domain = email.rpartition("@")
        if (not separator or not local or not domain or "." not in domain
                or domain.startswith(".") or domain.endswith(".")
                or any(char.isspace() for char in email)):
            raise PlatformError("a valid email address is required")
        if not isinstance(password, str) or not 12 <= len(password) <= 128:
            raise PlatformError("password must be 12–128 characters")
        account_id = str(uuid.uuid4())
        salt = secrets.token_bytes(16)
        with self._transaction() as db:
            try:
                db.execute(
                    "INSERT INTO accounts VALUES (?, ?, ?, ?, ?)",
                    (account_id, email, salt, self._password(password, salt), self.clock()),
                )
            except sqlite3.IntegrityError as exc:
                raise PlatformError("account already exists") from exc
        return account_id

    def authenticate(self, email: str, password: str) -> str:
        with self._connect() as db:
            row = db.execute(
                "SELECT id,password_salt,password_hash FROM accounts WHERE email=?",
                (str(email).strip().lower(),),
            ).fetchone()
        if row is None:
            # Perform a dummy PBKDF2 to reduce account-enumeration timing differences.
            self._password(str(password), b"opticraft-dummy-salt")
            raise PlatformError("invalid email or password")
        candidate = self._password(str(password), row["password_salt"])
        if not hmac.compare_digest(candidate, row["password_hash"]):
            raise PlatformError("invalid email or password")
        return row["id"]

    def create_browser_session(self, account_id: str) -> str:
        token = secrets.token_urlsafe(32)
        now = self.clock()
        with self._transaction() as db:
            self._require_account(db, account_id)
            db.execute("DELETE FROM browser_sessions WHERE expires_at<=?", (now,))
            db.execute(
                "INSERT INTO browser_sessions VALUES (?, ?, ?, ?)",
                (self._digest(token), account_id, now + BROWSER_SESSION_TTL, now),
            )
        return token

    @staticmethod
    def _require_account(db, account_id: str):
        if db.execute("SELECT 1 FROM accounts WHERE id=?", (account_id,)).fetchone() is None:
            raise PlatformError("account not found")

    def account_for_session(self, token: str) -> str:
        if not token:
            raise PlatformError("sign-in required")
        now = self.clock()
        with self._connection() as db:
            row = db.execute(
                "SELECT account_id FROM browser_sessions WHERE token_hash=? AND expires_at>?",
                (self._digest(token), now),
            ).fetchone()
        if row is None:
            raise PlatformError("sign-in required")
        return row["account_id"]

    def revoke_browser_session(self, token: str):
        with self._transaction() as db:
            db.execute("DELETE FROM browser_sessions WHERE token_hash=?", (self._digest(token),))

    def create_enrollment(self, account_id: str) -> str:
        code = secrets.token_urlsafe(24)
        now = self.clock()
        with self._transaction() as db:
            self._require_account(db, account_id)
            db.execute("DELETE FROM enrollments WHERE expires_at<=?", (now,))
            db.execute(
                "INSERT INTO enrollments VALUES (?, ?, ?, ?)",
                (self._digest(code), account_id, now + ENROLLMENT_TTL, now),
            )
        return code

    def claim_device(self, enrollment_code: str, device_id: str, name: str) -> str:
        try:
            device_id = str(uuid.UUID(device_id))
        except (ValueError, TypeError, AttributeError) as exc:
            raise PlatformError("invalid device ID") from exc
        name = self._validate_name(name)
        credential = secrets.token_urlsafe(48)
        now = self.clock()
        with self._transaction() as db:
            enrollment = db.execute(
                "SELECT account_id,expires_at FROM enrollments WHERE code_hash=?",
                (self._digest(str(enrollment_code)),),
            ).fetchone()
            if enrollment is None or enrollment["expires_at"] <= now:
                raise PlatformError("enrollment code is invalid or expired")
            try:
                db.execute(
                    """INSERT INTO devices
                       (id,account_id,name,credential_hash,connected,created_at)
                       VALUES (?,?,?,?,0,?)""",
                    (device_id, enrollment["account_id"], name, self._digest(credential), now),
                )
            except sqlite3.IntegrityError as exc:
                raise PlatformError("device is already registered") from exc
            db.execute("DELETE FROM enrollments WHERE code_hash=?", (self._digest(str(enrollment_code)),))
        return credential

    def authenticate_device(self, device_id: str, credential: str) -> bool:
        with self._transaction() as db:
            row = db.execute(
                "SELECT credential_hash FROM devices WHERE id=?", (device_id,)
            ).fetchone()
            if row is None or not hmac.compare_digest(row["credential_hash"], self._digest(credential)):
                return False
            db.execute("UPDATE devices SET connected=1,last_seen=? WHERE id=?", (self.clock(), device_id))
            return True

    def heartbeat(self, device_id: str, credential: str, game_running: bool = False) -> bool:
        # game_running is accepted as a transient status, not persisted or logged yet.
        del game_running
        with self._transaction() as db:
            row = db.execute(
                "SELECT credential_hash FROM devices WHERE id=?", (device_id,)
            ).fetchone()
            if row is None or not hmac.compare_digest(row["credential_hash"], self._digest(credential)):
                return False
            db.execute("UPDATE devices SET connected=1,last_seen=? WHERE id=?", (self.clock(), device_id))
            return True

    def disconnect_device(self, device_id: str, credential: str) -> bool:
        with self._transaction() as db:
            row = db.execute(
                "SELECT credential_hash FROM devices WHERE id=?", (device_id,)
            ).fetchone()
            if row is None or not hmac.compare_digest(row["credential_hash"], self._digest(credential)):
                return False
            db.execute("UPDATE devices SET connected=0 WHERE id=?", (device_id,))
            db.execute("DELETE FROM controller_sessions WHERE device_id=?", (device_id,))
            return True

    def list_devices(self, account_id: str) -> list[dict]:
        now = self.clock()
        with self._connect() as db:
            rows = db.execute(
                """SELECT id,name,connected,last_seen,created_at FROM devices
                   WHERE account_id=? ORDER BY created_at,id""", (account_id,)
            ).fetchall()
        return [{
            "id": row["id"], "name": row["name"],
            "connected": bool(row["connected"] and row["last_seen"] is not None
                              and now - row["last_seen"] <= DEVICE_STALE_AFTER),
            "lastSeen": row["last_seen"], "createdAt": row["created_at"],
        } for row in rows]

    def rename_device(self, account_id: str, device_id: str, name: str):
        name = self._validate_name(name)
        with self._transaction() as db:
            changed = db.execute(
                "UPDATE devices SET name=? WHERE id=? AND account_id=?",
                (name, device_id, account_id),
            ).rowcount
            if not changed:
                raise PlatformError("device not found")

    def revoke_device(self, account_id: str, device_id: str):
        with self._transaction() as db:
            changed = db.execute(
                "DELETE FROM devices WHERE id=? AND account_id=?",
                (device_id, account_id),
            ).rowcount
            if not changed:
                raise PlatformError("device not found")

    def create_controller_session(self, account_id: str, device_id: str) -> tuple[str, str]:
        session_id = str(uuid.uuid4())
        token = secrets.token_urlsafe(32)
        now = self.clock()
        with self._transaction() as db:
            db.execute("DELETE FROM controller_sessions WHERE expires_at<=?", (now,))
            device = db.execute(
                "SELECT id FROM devices WHERE id=? AND account_id=?",
                (device_id, account_id),
            ).fetchone()
            if device is None:
                raise PlatformError("device not found")
            db.execute("DELETE FROM controller_sessions WHERE device_id=?", (device_id,))
            db.execute(
                "INSERT INTO controller_sessions VALUES (?, ?, ?, ?, ?, ?)",
                (session_id, self._digest(token), device_id, account_id,
                 now + CONTROLLER_SESSION_TTL, now),
            )
        return session_id, token

    def authorize_controller(self, session_id: str, token: str, device_id: str) -> bool:
        with self._connect() as db:
            row = db.execute(
                """SELECT 1 FROM controller_sessions
                   WHERE id=? AND token_hash=? AND device_id=? AND expires_at>?""",
                (session_id, self._digest(token), device_id, self.clock()),
            ).fetchone()
        return row is not None

    def controller_device_for_session(self, account_id: str, session_id: str, token: str) -> str:
        with self._connection() as db:
            row = db.execute(
                """SELECT device_id FROM controller_sessions
                   WHERE id=? AND account_id=? AND token_hash=? AND expires_at>?""",
                (session_id, account_id, self._digest(token), self.clock()),
            ).fetchone()
        if row is None:
            raise PlatformError("controller session is invalid or expired")
        return row["device_id"]

    def current_controller_session_id(self, account_id: str, device_id: str) -> str | None:
        with self._connection() as db:
            row = db.execute(
                """SELECT id FROM controller_sessions
                   WHERE account_id=? AND device_id=? AND expires_at>?
                   ORDER BY created_at DESC LIMIT 1""",
                (account_id, device_id, self.clock()),
            ).fetchone()
        return row["id"] if row else None

    def revoke_controller_session(self, account_id: str, session_id: str):
        with self._transaction() as db:
            db.execute(
                "DELETE FROM controller_sessions WHERE id=? AND account_id=?",
                (session_id, account_id),
            )

    def revoke_all_account_sessions(self, account_id: str):
        with self._transaction() as db:
            db.execute("DELETE FROM browser_sessions WHERE account_id=?", (account_id,))
            db.execute("DELETE FROM controller_sessions WHERE account_id=?", (account_id,))
