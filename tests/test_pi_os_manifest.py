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

    def test_pi_profile_balances_console_visuals_and_gameplay(self):
        root = Path(__file__).resolve().parents[1]
        tuning = (root / "src/platform/tuning/PlatformPiTuning.h").read_text(encoding="utf-8")
        # Preserve visible gameplay while bounding the expensive simulation
        # work using the Wii/PS2 profiles as hardware-tested references.
        self.assertIn("#  define PLATFORM_MAX_LIVE_MOBS 16", tuning)
        self.assertIn("#  define PLATFORM_CHUNK_CACHE_RADIUS 4", tuning)
        self.assertIn("#  define PLATFORM_CHUNK_UNLOAD_RADIUS 5", tuning)
        self.assertIn("#  define PLATFORM_MESH_STAGING_SLOTS 1", tuning)
        self.assertIn("#  define PLATFORM_RANDOM_TICK_CHUNK_RADIUS 3", tuning)
        self.assertIn("#  define PLATFORM_RANDOM_TICK_CHUNKS_PER_TICK 9", tuning)
        self.assertIn("#  define PLATFORM_LIMIT_ENTITY_RENDER_DISTANCE 1", tuning)
        self.assertIn("#  define PLATFORM_ENTITY_RENDER_RADIUS_BLOCKS 64.0f", tuning)
        self.assertIn("#  define PLATFORM_FAST_PARTICLE_PHYSICS 1", tuning)
        self.assertIn("#  define PLATFORM_MAX_PARTICLES_PER_LAYER 256", tuning)
        self.assertIn("#  define PLATFORM_SKIP_ENTITY_SHADOWS 1", tuning)
        # Clouds, weather, block-breaking feedback and ordinary particle
        # rendering remain enabled; the profile limits cost, not core gameplay.
        self.assertNotIn("#  define PLATFORM_SKIP_WORLD_PARTICLES 1", tuning)
        self.assertNotIn("#  define PLATFORM_SKIP_RAIN_SNOW 1", tuning)
        self.assertNotIn("#  define PLATFORM_SKIP_CLOUDS 1", tuning)

    def test_pi_texture_quality_uses_small_mipmap_chain(self):
        root = Path(__file__).resolve().parents[1]
        tuning = (root / "src/platform/tuning/PlatformPiTuning.h").read_text(encoding="utf-8")
        render = (root / "src/net/minecraft/src/RenderEngine.cpp").read_text(encoding="utf-8")
        self.assertIn("#  define PLATFORM_DEFAULT_MIPMAP_LEVEL 2", tuning)
        self.assertIn("renderTextureImageRgba(level", render)
        self.assertIn("nativeMaxLevel", render)

    def test_pi_terrain_cursor_avoids_arm1176_integer_division(self):
        root = Path(__file__).resolve().parents[1]
        renderer = (root / "src/pi/minecraft/WorldRendererPi.cpp").read_text(encoding="utf-8")
        self.assertIn("const int_t lx = cursor & 15;", renderer)
        self.assertIn("const int_t yz = cursor >> 4;", renderer)
        self.assertIn("const int_t lz = yz & 15;", renderer)
        self.assertIn("const int_t ly = yz >> 4;", renderer)
        self.assertNotIn("cursor % sizeWidth", renderer)
        self.assertNotIn("cursor / sizeWidth", renderer)


class PiArtifactStagingTests(unittest.TestCase):
    REQUIRED_ASSETS = (
        "terrain.png",
        "font/default.png", "font/alternate.png",
        "gui/gui.png", "gui/icons.png", "gui/items.png", "gui/background.png",
        "gui/inventory.png", "gui/crafting.png", "gui/furnace.png",
        "gui/container.png", "gui/trap.png", "gui/alchemy.png", "gui/enchant.png",
        "gui/allitems.png",
        "title/mojang.png", "title/mclogo.png", "title/splashes.txt",
        *(f"title/bg/panorama{i}.png" for i in range(6)),
        "terrain/sun.png", "terrain/moon_phases.png",
        "environment/clouds.png", "environment/rain.png", "environment/snow.png",
        "misc/tunnel.png", "misc/pumpkinblur.png", "misc/vignette.png",
        "item/xporb.png", "item/chest.png", "item/largechest.png", "item/arrows.png",
        "mob/char.png", "armor/power.png", "achievement/bg.png",
        "legacy/title.png", "legacy/panorama.png", "legacy/logo1.png", "legacy/logo2.png",
        "legacy/scroll_down.png", "legacy/pointer_panel.png", "legacy/tick.png",
        "legacy/tickbox.png", "legacy/tickbox_hovered.png", "cursor.png",
    )

    def _make_artifact(self, root, missing=(), status="READY_FOR_HARDWARE_TEST", audio=True):
        import hashlib

        artifact = root / "artifact"
        assets = artifact / "bin" / "assets"
        assets.mkdir(parents=True)
        binary = artifact / "bin" / "OptiCraft"
        binary.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        binary.chmod(0o755)
        missing = set(missing)
        for relative in self.REQUIRED_ASSETS:
            if relative in missing:
                continue
            target = assets / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b"test-only-placeholder")
        if audio:
            resources = artifact / "bin" / "resources" / "newsound"
            resources.mkdir(parents=True, exist_ok=True)
            (resources / "test.ogg").write_bytes(b"test-only-audio-placeholder")
        (artifact / "RUNTIME-STATUS.txt").write_text(status + "\n", encoding="utf-8")
        (artifact / "MISSING-ASSETS.txt").write_text(
            "" if status == "READY_FOR_HARDWARE_TEST" else "missing\n",
            encoding="utf-8",
        )
        files = sorted(p for p in (artifact / "bin").rglob("*") if p.is_file())
        checksums = "".join(
            f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.relative_to(artifact).as_posix()}\n"
            for p in files
        )
        (artifact / "SHA256SUMS").write_text(checksums, encoding="utf-8")
        return artifact

    def test_ready_artifact_stages_only_after_all_required_assets_exist(self):
        root = Path(__file__).resolve().parents[1]
        script = root / "os/stage-pi1-artifact.sh"
        with tempfile.TemporaryDirectory() as temp:
            temp_root = Path(temp)
            artifact = self._make_artifact(temp_root)
            destination = temp_root / "repo"
            result = subprocess.run(
                ["bash", str(script), str(artifact), str(destination)],
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue((destination / "bin/pi1/OptiCraft").is_file())
            self.assertTrue((destination / "data/assets/terrain.png").is_file())

    def test_ready_label_is_rejected_if_any_required_asset_is_missing(self):
        root = Path(__file__).resolve().parents[1]
        script = root / "os/stage-pi1-artifact.sh"
        with tempfile.TemporaryDirectory() as temp:
            temp_root = Path(temp)
            artifact = self._make_artifact(temp_root, missing={"gui/crafting.png"})
            destination = temp_root / "repo"
            result = subprocess.run(
                ["bash", str(script), str(artifact), str(destination)],
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, 3)
            self.assertIn("gui/crafting.png", result.stderr)
            self.assertFalse((destination / "bin/pi1/OptiCraft").exists())

    def test_ready_label_is_rejected_when_legacy_menu_texture_is_missing(self):
        root = Path(__file__).resolve().parents[1]
        script = root / "os/stage-pi1-artifact.sh"
        with tempfile.TemporaryDirectory() as temp:
            temp_root = Path(temp)
            artifact = self._make_artifact(
                temp_root, missing={"legacy/tickbox_hovered.png"}
            )
            destination = temp_root / "repo"
            result = subprocess.run(
                ["bash", str(script), str(artifact), str(destination)],
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, 3)
            self.assertIn("legacy/tickbox_hovered.png", result.stderr)
            self.assertFalse((destination / "bin/pi1/OptiCraft").exists())

    def test_ready_label_is_rejected_when_supported_audio_is_missing(self):
        root = Path(__file__).resolve().parents[1]
        script = root / "os/stage-pi1-artifact.sh"
        with tempfile.TemporaryDirectory() as temp:
            temp_root = Path(temp)
            artifact = self._make_artifact(temp_root, audio=False)
            destination = temp_root / "repo"
            result = subprocess.run(
                ["bash", str(script), str(artifact), str(destination)],
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, 3)
            self.assertIn("contains no supported OGG, WAV, APCM ADP, or 16-bit PCM audio", result.stderr)
            self.assertFalse((destination / "bin/pi1/OptiCraft").exists())

    def test_incomplete_artifact_is_not_staged_as_a_game(self):
        root = Path(__file__).resolve().parents[1]
        script = root / "os/stage-pi1-artifact.sh"
        with tempfile.TemporaryDirectory() as temp:
            temp_root = Path(temp)
            artifact = self._make_artifact(
                temp_root, status="INCOMPLETE_MISSING_ASSETS"
            )
            destination = temp_root / "repo"
            result = subprocess.run(
                ["bash", str(script), str(artifact), str(destination)],
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertFalse((destination / "bin/pi1/OptiCraft").exists())


if __name__ == "__main__":
    unittest.main()
