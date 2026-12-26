import importlib.util
import sys
import types
import unittest
from pathlib import Path


class FakeUInput:
    def __init__(self, *args, **kwargs):
        self.events = []

    def write(self, event_type, code, value):
        self.events.append((event_type, code, value))

    def syn(self):
        self.events.append(("SYN", 0, 0))

    def close(self):
        pass


class FakeDevice:
    def __init__(self, path, name, caps):
        self.path, self.name, self._caps = path, name, caps

    def capabilities(self):
        return self._caps

    def close(self):
        pass


class ControllerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        codes = types.SimpleNamespace(
            EV_KEY=1, EV_REL=2, REL_X=0, REL_Y=1,
            KEY_W=17, KEY_A=30, KEY_S=31, KEY_D=32, KEY_SPACE=57,
            KEY_LEFTSHIFT=42, KEY_LEFTCTRL=29, KEY_E=18, KEY_ESC=1,
            KEY_Q=16, KEY_1=2, KEY_2=3, KEY_3=4, KEY_4=5, KEY_5=6,
            KEY_6=7, KEY_7=8, KEY_8=9, KEY_9=10, KEY_ENTER=28,
            BTN_LEFT=272, BTN_RIGHT=273, BTN_MIDDLE=274,
        )
        fake = types.ModuleType("evdev")
        fake.UInput = FakeUInput
        fake.InputDevice = FakeDevice
        fake.list_devices = lambda: []
        fake.ecodes = codes
        sys.modules["evdev"] = fake
        path = Path(__file__).resolve().parents[1] / "os/control/control_server.py"
        spec = importlib.util.spec_from_file_location("opticraft_control_server", path)
        cls.server = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.server)

    def setUp(self):
        self.server.release()
        self.server.ui.events.clear()

    def test_key_state_and_release_all_are_consistent(self):
        code = self.server.KEYS["w"]
        self.server.emit_key(code, 1)
        self.assertIn(code, self.server.held)
        self.server.release()
        self.assertNotIn(code, self.server.held)
        self.assertIn((self.server.e.EV_KEY, code, 0), self.server.ui.events)

    def test_look_delta_is_clamped(self):
        self.server.emit_look(999, -999)
        self.assertIn((self.server.e.EV_REL, self.server.e.REL_X, 120), self.server.ui.events)
        self.assertIn((self.server.e.EV_REL, self.server.e.REL_Y, -120), self.server.ui.events)

    def test_physical_keyboard_signature_avoids_wasd_only_false_positive(self):
        c = self.server.e
        partial = {c.EV_KEY: [c.KEY_W, c.KEY_A, c.KEY_S, c.KEY_D]}
        full = {c.EV_KEY: [c.KEY_W, c.KEY_A, c.KEY_S, c.KEY_D,
                           c.KEY_ENTER, c.KEY_SPACE, c.KEY_LEFTSHIFT]}
        devices = {
            "/dev/input/event0": FakeDevice("/dev/input/event0", "Controller", partial),
            "/dev/input/event1": FakeDevice("/dev/input/event1", "Keyboard", full),
        }
        self.server.list_devices = lambda: list(devices)
        self.server.InputDevice = lambda path: devices[path]
        self.assertEqual(self.server.physical_devices(), (True, False))

    def test_virtual_keyboard_is_not_detected_as_physical(self):
        c = self.server.e
        full = {c.EV_KEY: [c.KEY_W, c.KEY_A, c.KEY_S, c.KEY_D,
                           c.KEY_ENTER, c.KEY_SPACE, c.KEY_LEFTSHIFT]}
        device = FakeDevice("/dev/input/event9", self.server.VIRTUAL_NAME, full)
        self.server.list_devices = lambda: ["/dev/input/event9"]
        self.server.InputDevice = lambda path: device
        self.assertEqual(self.server.physical_devices(), (False, False))


if __name__ == "__main__":
    unittest.main()
