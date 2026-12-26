import hashlib
import importlib.util
import lzma
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "opticraft_imager_manifest", ROOT / "os/create-imager-manifest.py"
)
MANIFEST_MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MANIFEST_MODULE)


class ImagerManifestTests(unittest.TestCase):
    def test_manifest_describes_local_pi1_image_and_cloud_init(self):
        image_bytes = b"opticraft-test-image" * 128
        with tempfile.TemporaryDirectory() as directory:
            image = Path(directory) / "opticraft-test.img.xz"
            compressed = lzma.compress(image_bytes)
            image.write_bytes(compressed)
            manifest = MANIFEST_MODULE.create_manifest(image)

        entry = manifest["os_list"][0]
        self.assertEqual(entry["extract_size"], len(image_bytes))
        self.assertEqual(entry["extract_sha256"], hashlib.sha256(image_bytes).hexdigest())
        self.assertEqual(entry["image_download_size"], len(compressed))
        self.assertEqual(entry["init_format"], "cloudinit-rpi")
        self.assertEqual(entry["devices"], MANIFEST_MODULE.PI1_TAGS)
        self.assertEqual(manifest["imager"]["devices"][0]["tags"], MANIFEST_MODULE.PI1_TAGS)

    def test_manifest_rejects_non_image_files(self):
        with tempfile.TemporaryDirectory() as directory:
            wrong_file = Path(directory) / "not-an-image.zip"
            wrong_file.write_bytes(b"not an image")
            with self.assertRaises(ValueError):
                MANIFEST_MODULE.create_manifest(wrong_file)

    def test_cloud_init_is_enabled_in_pi_gen_config(self):
        config = (ROOT / "os/pi-gen/config").read_text()
        self.assertIn('ENABLE_CLOUD_INIT="1"', config)


if __name__ == "__main__":
    unittest.main()
