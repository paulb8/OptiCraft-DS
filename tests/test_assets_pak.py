import importlib.util
import struct
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "os/extract-assets-pak.py"
SPEC = importlib.util.spec_from_file_location("opticraft_pak_extract", SCRIPT)
PAK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PAK)


def make_pak(path, entries):
    records = sorted(entries.items(), key=lambda item: (PAK.fnv1a(item[0]), item[0].lower()))
    names = bytearray()
    table_rows = []
    for name, payload in records:
        name_offset = len(names)
        names.extend(name.encode("utf-8") + b"\0")
        table_rows.append((PAK.fnv1a(name), name_offset, payload))
    table_offset = 32
    names_offset = table_offset + len(records) * 16
    cursor = ((names_offset + len(names) + 63) // 64) * 64
    table = bytearray()
    payloads = []
    for key_hash, name_offset, payload in table_rows:
        table.extend(struct.pack(">4I", key_hash, name_offset, cursor, len(payload)))
        payloads.append((cursor, payload))
        cursor = ((cursor + len(payload) + 63) // 64) * 64
    header = struct.pack(">4s7I", b"MCPK", 1, len(records), table_offset,
                         names_offset, len(names), 64, 0)
    blob = bytearray(cursor)
    blob[:32] = header
    blob[table_offset:table_offset + len(table)] = table
    blob[names_offset:names_offset + len(names)] = names
    for offset, payload in payloads:
        blob[offset:offset + len(payload)] = payload
    path.write_bytes(blob)


class PakExtractionTests(unittest.TestCase):
    def test_extracts_assets_resources_and_skips_irx(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pak = root / "assets.pak"
            make_pak(pak, {
                "assets/terrain.png": b"terrain",
                "resources/sound/test.adp": b"sound",
                "irx/iomanX.irx": b"module",
            })
            out = root / "out"
            report = PAK.extract(pak, out)
            self.assertEqual((out / "assets/terrain.png").read_bytes(), b"terrain")
            self.assertEqual((out / "resources/sound/test.adp").read_bytes(), b"sound")
            self.assertFalse((out / "irx").exists())
            self.assertEqual(report["extracted"], 2)
            self.assertEqual(report["ignored_irx"], 1)
            self.assertTrue((out / "ASSET-MANIFEST.json").is_file())

    def test_rejects_path_traversal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pak = root / "bad.pak"
            make_pak(pak, {"assets/../escape.txt": b"no"})
            with self.assertRaises(ValueError):
                PAK.extract(pak, root / "out")

    def test_rejects_bad_magic(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pak = root / "bad.pak"
            pak.write_bytes(b"NOPE" + b"\0" * 64)
            with self.assertRaises(ValueError):
                PAK.extract(pak, root / "out")


if __name__ == "__main__":
    unittest.main()
