#!/usr/bin/env python3
"""Safely extract the MCPK v1 OptiCraft asset archive into assets/ and resources/."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import struct
import tempfile

MAGIC = b"MCPK"
VERSION = 1
HEADER = struct.Struct(">4s7I")
ENTRY = struct.Struct(">4I")
MAX_ENTRIES = 100_000
MAX_NAMES = 16 * 1024 * 1024


def fnv1a(text: str) -> int:
    value = 0x811C9DC5
    for byte in text.lower().encode("utf-8"):
        value = ((value ^ byte) * 0x01000193) & 0xFFFFFFFF
    return value


def safe_relative_name(raw: bytes) -> str:
    try:
        name = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise ValueError("archive contains a non-UTF-8 path") from exc
    name = name.replace("\\", "/")
    path = PurePosixPath(name)
    if not name or path.is_absolute() or any(part in ("", ".", "..") for part in name.split("/")):
        raise ValueError(f"unsafe archive path: {name!r}")
    if path.parts[0] not in ("assets", "resources", "irx"):
        raise ValueError(f"unknown archive namespace: {name!r}")
    return path.as_posix()


def extract(archive: Path, destination: Path) -> dict:
    size = archive.stat().st_size
    with archive.open("rb") as source:
        header = source.read(HEADER.size)
        if len(header) != HEADER.size:
            raise ValueError("truncated MCPK header")
        magic, version, count, table_offset, names_offset, names_bytes, data_align, _reserved = HEADER.unpack(header)
        if magic != MAGIC or version != VERSION:
            raise ValueError("unsupported archive: expected MCPK version 1")
        if count > MAX_ENTRIES or names_bytes > MAX_NAMES:
            raise ValueError("archive table exceeds safety limits")
        table_end = table_offset + count * ENTRY.size
        names_end = names_offset + names_bytes
        if table_offset < HEADER.size or table_end > names_offset or names_end > size:
            raise ValueError("archive table/name offsets are out of bounds")
        if data_align == 0 or data_align > 1_048_576:
            raise ValueError("invalid data alignment")
        source.seek(table_offset)
        table = source.read(count * ENTRY.size)
        source.seek(names_offset)
        names = source.read(names_bytes)
        if len(table) != count * ENTRY.size or len(names) != names_bytes:
            raise ValueError("truncated archive index")

        rows = []
        previous = None
        seen = set()
        for index in range(count):
            stored_hash, name_offset, data_offset, data_size = ENTRY.unpack_from(table, index * ENTRY.size)
            if name_offset >= names_bytes:
                raise ValueError(f"entry {index}: name offset outside name table")
            end = names.find(b"\0", name_offset)
            if end < 0:
                raise ValueError(f"entry {index}: unterminated path")
            name = safe_relative_name(names[name_offset:end])
            folded = name.lower()
            if stored_hash != fnv1a(name):
                raise ValueError(f"entry {index}: path hash mismatch for {name}")
            sort_key = (stored_hash, folded)
            if previous is not None and sort_key < previous:
                raise ValueError("archive index is not sorted by (hash, name)")
            previous = sort_key
            if folded in seen:
                raise ValueError(f"duplicate archive path: {name}")
            seen.add(folded)
            if data_offset > size or data_size > size - data_offset:
                raise ValueError(f"entry {index}: data range outside archive")
            if data_offset < names_end:
                raise ValueError(f"entry {index}: data overlaps archive index")
            if data_offset % data_align:
                raise ValueError(f"entry {index}: data offset violates alignment")
            rows.append((name, data_offset, data_size))

        destination.mkdir(parents=True, exist_ok=True)
        written = []
        ignored = 0
        for name, offset, length in rows:
            namespace, relative = name.split("/", 1)
            if namespace == "irx":
                ignored += 1
                continue
            target = destination / namespace / Path(*PurePosixPath(relative).parts)
            target.parent.mkdir(parents=True, exist_ok=True)
            digest = hashlib.sha256()
            with tempfile.NamedTemporaryFile(dir=target.parent, prefix=".opticraft-", delete=False) as temp:
                temp_path = Path(temp.name)
                try:
                    source.seek(offset)
                    remaining = length
                    while remaining:
                        chunk = source.read(min(1024 * 1024, remaining))
                        if not chunk:
                            raise ValueError(f"truncated data for {name}")
                        temp.write(chunk)
                        digest.update(chunk)
                        remaining -= len(chunk)
                    temp.flush()
                    os.fsync(temp.fileno())
                except Exception:
                    temp_path.unlink(missing_ok=True)
                    raise
            os.replace(temp_path, target)
            written.append({"path": f"{namespace}/{relative}", "size": length, "sha256": digest.hexdigest()})

    manifest = {
        "format": "MCPK",
        "version": VERSION,
        "archive": archive.name,
        "entries": len(rows),
        "extracted": len(written),
        "ignored_irx": ignored,
        "files": written,
    }
    (destination / "ASSET-MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("destination", type=Path, help="directory that will receive assets/ and resources/")
    args = parser.parse_args()
    try:
        report = extract(args.archive, args.destination)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(f"Extracted {report['extracted']} files; ignored {report['ignored_irx']} IRX entries.")
    print(f"Manifest: {args.destination / 'ASSET-MANIFEST.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
