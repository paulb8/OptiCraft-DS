#!/usr/bin/env python3
"""Create, verify, and restore SQLite platform database backups safely."""
from __future__ import annotations

import argparse
import os
import sqlite3
import tempfile
from pathlib import Path
from contextlib import closing
from urllib.parse import quote


def _readonly_connection(path: Path) -> sqlite3.Connection:
    if path.is_symlink() or not path.is_file():
        raise RuntimeError(f"database file is missing or unsafe: {path}")
    uri = "file:" + quote(str(path.resolve()), safe="/") + "?mode=ro"
    return sqlite3.connect(uri, uri=True, timeout=10)


def _prepare_destination(destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    if destination.parent.is_symlink() or destination.is_symlink():
        raise RuntimeError("backup destination must not be a symbolic link")
    if destination.exists():
        raise FileExistsError(f"destination already exists: {destination}")
    os.chmod(destination.parent, 0o700)


def verify_database(path: str | Path) -> None:
    database = Path(path)
    with _readonly_connection(database) as connection:
        result = connection.execute("PRAGMA integrity_check").fetchone()
        if result is None or result[0] != "ok":
            raise RuntimeError(f"SQLite integrity check failed: {result[0] if result else 'no result'}")
        foreign_key_errors = connection.execute("PRAGMA foreign_key_check").fetchall()
        if foreign_key_errors:
            raise RuntimeError(f"SQLite foreign-key check failed: {len(foreign_key_errors)} violation(s)")


def clone_database(source: str | Path, destination: str | Path) -> Path:
    source_path = Path(source)
    destination_path = Path(destination)
    if source_path.resolve() == destination_path.resolve():
        raise ValueError("source and destination must be different files")
    _prepare_destination(destination_path)
    fd, temporary_name = tempfile.mkstemp(
        prefix=destination_path.name + ".", suffix=".tmp",
        dir=str(destination_path.parent)
    )
    os.fchmod(fd, 0o600)
    os.close(fd)
    temporary_path = Path(temporary_name)
    try:
        with closing(_readonly_connection(source_path)) as source_db:
            with closing(sqlite3.connect(str(temporary_path), timeout=10)) as destination_db:
                source_db.backup(destination_db)
                check = destination_db.execute("PRAGMA integrity_check").fetchone()
                if check is None or check[0] != "ok":
                    raise RuntimeError("new database failed SQLite integrity_check")
                foreign_key_errors = destination_db.execute(
                    "PRAGMA foreign_key_check"
                ).fetchall()
                if foreign_key_errors:
                    raise RuntimeError("new database failed SQLite foreign_key_check")
                destination_db.commit()
        os.chmod(temporary_path, 0o600)
        # link() creates the final name without overwriting a destination that appeared after the initial check.
        os.link(temporary_path, destination_path, follow_symlinks=False)
        temporary_path.unlink()
        directory_fd = os.open(str(destination_path.parent), os.O_RDONLY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
        return destination_path
    finally:
        try:
            temporary_path.unlink()
        except FileNotFoundError:
            pass


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    backup = subparsers.add_parser("backup", help="create a consistent online SQLite backup")
    backup.add_argument("database", help="source SQLite database")
    backup.add_argument("destination", help="new backup file; must not already exist")
    verify = subparsers.add_parser("verify", help="check SQLite integrity and foreign keys")
    verify.add_argument("database", help="SQLite backup or database file")
    restore = subparsers.add_parser(
        "restore", help="restore a backup into a new file without overwriting an existing database"
    )
    restore.add_argument("backup", help="source backup file")
    restore.add_argument("destination", help="new restored database path")
    args = parser.parse_args()

    if args.command == "verify":
        verify_database(args.database)
        print(f"Database integrity verified: {args.database}")
        return 0

    source = args.database if args.command == "backup" else args.backup
    result = clone_database(source, args.destination)
    print(f"Created verified SQLite copy: {result}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
