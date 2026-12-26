import hashlib
import json
import lzma
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class ImagerManifestTests(unittest.TestCase):
    def test_manifest_points_to_local_image_and_verifies_uncompressed_bytes(self):
        root = Path(__file__).resolve().parents[1]
        script = root / "os/create-imager-manifest.py"
        payload = b"OptiCraft Pi image test payload\x00\x01"
        with tempfile.TemporaryDirectory() as temp:
            image = Path(temp) / "opticraft-pi-os.img.xz"
            image.write_bytes(lzma.compress(payload))
            subprocess.run([sys.executable, str(script), str(image)], check=True)
            manifest_path = Path(temp) / "opticraft-pi-os.rpi-imager-manifest"
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
            entry = manifest["os_list"][0]
            self.assertEqual(entry["url"], image.resolve().as_uri())
            self.assertEqual(entry["extract_size"], len(payload))
            self.assertEqual(entry["extract_sha256"], hashlib.sha256(payload).hexdigest())
            self.assertEqual(entry["image_download_size"], image.stat().st_size)
            self.assertEqual(entry["init_format"], "cloudinit-rpi")
            self.assertIn("user_required", entry["capabilities"])
            self.assertEqual(entry["devices"], manifest["imager"]["devices"][0]["tags"])

    def test_cloud_init_is_enabled_for_imager_customisation(self):
        root = Path(__file__).resolve().parents[1]
        config = (root / "os/pi-gen/config").read_text(encoding="utf-8")
        self.assertIn('ENABLE_CLOUD_INIT="1"', config)
        self.assertIn('TARGET_HOSTNAME="opticraft"', config)

    def test_manifest_rejects_non_xz_image(self):
        root = Path(__file__).resolve().parents[1]
        script = root / "os/create-imager-manifest.py"
        with tempfile.TemporaryDirectory() as temp:
            image = Path(temp) / "not-an-image.zip"
            image.write_bytes(b"not an image")
            result = subprocess.run(
                [sys.executable, str(script), str(image)],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(result.returncode, 0)


class PiKeyboardAndTextureTests(unittest.TestCase):
    def test_pi_uses_sdl_keyboard_backend(self):
        root = Path(__file__).resolve().parents[1]
        cmake = (root / "cmake/pi1.cmake").read_text(encoding="utf-8")
        selection = (root / "cmake/SourceSelection.cmake").read_text(encoding="utf-8")
        display = (root / "src/pc/lwjgl/Display.cpp").read_text(encoding="utf-8")
        keyboard = (root / "src/pc/lwjgl/Keyboard.cpp").read_text(encoding="utf-8")
        self.assertIn("mcbeta_select_platform_backends(PI_SOURCES PC GLES2 PC)", cmake)
        self.assertIn('platform InputBackend ${platform}', selection)
        self.assertIn("SDL_PollEvent", display)
        self.assertIn("Keyboard::detail::pushEvent(e)", display)
        self.assertIn("SDL_KEYDOWN", keyboard)
        self.assertIn("SDL_KEYUP", keyboard)

    def test_pi_texture_quality_uses_small_mipmap_chain(self):
        root = Path(__file__).resolve().parents[1]
        tuning = (root / "src/platform/tuning/PlatformPiTuning.h").read_text(encoding="utf-8")
        render = (root / "src/net/minecraft/src/RenderEngine.cpp").read_text(encoding="utf-8")
        self.assertIn("#  define PLATFORM_DEFAULT_MIPMAP_LEVEL 2", tuning)
        self.assertIn("renderTextureImageRgba(level", render)
        self.assertIn("nativeMaxLevel", render)


    def test_keyboard_and_mouse_queues_clear_when_window_loses_focus(self):
        root = Path(__file__).resolve().parents[1]
        display = (root / "src/pc/lwjgl/Display.cpp").read_text(encoding="utf-8")
        keyboard_h = (root / "src/pc/lwjgl/Keyboard.h").read_text(encoding="utf-8")
        keyboard = (root / "src/pc/lwjgl/Keyboard.cpp").read_text(encoding="utf-8")
        mouse_h = (root / "src/pc/lwjgl/Mouse.h").read_text(encoding="utf-8")
        mouse = (root / "src/pc/lwjgl/Mouse.cpp").read_text(encoding="utf-8")
        self.assertIn("SDL_WINDOWEVENT_FOCUS_LOST", display)
        self.assertIn("Keyboard::detail::clearEvents()", display)
        self.assertIn("Mouse::detail::clearEvents()", display)
        self.assertIn("void clearEvents();", keyboard_h)
        self.assertIn("void clearEvents();", mouse_h)
        self.assertIn("event_queue = std::queue<Event>();", keyboard)
        self.assertIn("event_queue = std::queue<Event>();", mouse)

if __name__ == "__main__":
    unittest.main()
