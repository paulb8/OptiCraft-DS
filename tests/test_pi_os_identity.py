import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class OptiCraftOSIdentityTests(unittest.TestCase):
    def test_pi_gen_omits_upstream_desktop_stage(self):
        config = (ROOT / "os/pi-gen/config").read_text(encoding="utf-8")
        match = re.search(r'^STAGE_LIST="([^"]+)"$', config, re.MULTILINE)
        self.assertIsNotNone(match, "pi-gen STAGE_LIST must be explicit")
        stages = match.group(1).split()
        self.assertEqual(stages, ["stage0", "stage1", "stage-opticraft"])
        self.assertNotIn("stage2", stages)

    def test_rootfs_has_opticraft_distribution_identity(self):
        stage = (ROOT / "os/pi-gen/stage-opticraft/00-install-opticraft/00-run.sh").read_text(
            encoding="utf-8"
        )
        self.assertIn('NAME="OptiCraft OS"', stage)
        self.assertIn('PRETTY_NAME="OptiCraft OS - Raspberry Pi Edition"', stage)
        self.assertIn("ID=debian", stage)
        self.assertIn("VARIANT_ID=opticraft", stage)
        self.assertIn("/etc/issue", stage)
        self.assertIn("/etc/motd", stage)

    def test_appliance_defaults_to_text_target_and_auto_game_service(self):
        chroot = (
            ROOT / "os/pi-gen/stage-opticraft/00-install-opticraft/00-run-chroot.sh"
        ).read_text(encoding="utf-8")
        service = (ROOT / "os/systemd/opticraft-game.service").read_text(
            encoding="utf-8"
        )
        self.assertIn("systemctl set-default multi-user.target", chroot)
        self.assertIn("systemctl enable opticraft-game.service", chroot)
        self.assertIn("WantedBy=multi-user.target", service)
        self.assertIn("ConditionPathIsExecutable=/opt/opticraft/bin/OptiCraft", service)
        self.assertIn("ConditionPathExists=/opt/opticraft/bin/assets/terrain.png", service)

    def test_game_service_owns_a_foreground_virtual_terminal(self):
        service = (ROOT / "os/systemd/opticraft-game.service").read_text(
            encoding="utf-8"
        )
        self.assertIn("Conflicts=getty@tty1.service", service)
        self.assertIn("TTYPath=/dev/tty1", service)
        self.assertIn("StandardInput=tty-force", service)
        self.assertIn("TTYReset=yes", service)
        self.assertIn("TTYVHangup=yes", service)
        self.assertIn("TTYVTDisallocate=yes", service)


if __name__ == "__main__":
    unittest.main()
