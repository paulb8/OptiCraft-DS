#!/usr/bin/env python3
"""Drives the DS ROM in a headless melonDS through Qt's VNC display.

    tools/ds/drive.py "wait 40; shot menu; key a; wait 2; touch 128 96; shot after"

Commands (separated by ';'):
    wait S          sleep S seconds
    shot NAME       save .dsrun/shots/NAME.png (both DS screens, 256x384)
    key K [S]       press DS button K for S seconds (default 0.15):
                    a b x y l r start select up down left right
    hold K / release K
    state N         load melonDS save state slot N (the .mlN file beside the ROM
                    the emulator was started with)
    touch X Y [S]   tap the bottom screen at DS coordinates (0-255, 0-191)
    drag X1 Y1 X2 Y2 [S]
The emulator is started first and killed at the end; the game's debug.log can
then be read with tools/ds/log.sh as usual.
"""
import os, socket, struct, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# DSRUN=<dir>: drive an independent copy (see run.sh) and leave every other
# melonDS alone, including a window the user is playing in.
PRIVATE = os.environ.get('DSRUN')
RUN = PRIVATE or os.path.join(ROOT, '.dsrun')
PORT = 5998 if PRIVATE else 5999
WIN_W, WIN_H = 256, 384 + 40   # window asked for; screens are located at runtime
# Which keyboard key melonDS has each DS button on is the user's choice and
# changes; it is read from the emulator's own config, so the keys sent here are
# always the ones it is listening for. Qt key code -> the X keysym VNC sends.
QT_SPECIAL = {0x01000000: 0xff1b, 0x01000001: 0xff09, 0x01000003: 0xff08, 0x01000004: 0xff0d, 0x01000005: 0xff8d,
              0x01000012: 0xff51, 0x01000013: 0xff52, 0x01000014: 0xff53, 0x01000015: 0xff54,
              0x01000020: 0xffe1, 0x01000021: 0xffe3, 0x01000023: 0xffe9}
BUTTONS = {'a': 'A', 'b': 'B', 'x': 'X', 'y': 'Y', 'l': 'L', 'r': 'R', 'start': 'Start', 'select': 'Select',
           'up': 'Up', 'down': 'Down', 'left': 'Left', 'right': 'Right',
           'lid': 'HK_Lid', 'power': 'HK_PowerButton'}  # emulator hotkeys, see private.sh


def load_keys():
    import tomllib
    with open(os.path.join(RUN, 'config', 'melonDS', 'melonDS.toml'), 'rb') as f:
        mapped = tomllib.load(f)['Instance0']['Keyboard']
    keys = {}
    for name, entry in BUTTONS.items():
        code = mapped.get(entry, -1)
        if code < 0 and code != -1:
            code &= 0x7fffffff  # melonDS marks a modifier key (shift, ctrl) with the top bit
        if code in QT_SPECIAL:
            keys[name] = QT_SPECIAL[code]
        elif 0x20 <= code < 0x7f:
            keys[name] = ord(chr(code).lower())
        else:
            keys[name] = None  # only a problem if a script presses it, see key_for()
    return keys


def key_for(name):
    if KEYS[name] is None:
        raise SystemExit(f'DS button {name} is on a key this script cannot send: '
                         'map it to a letter, digit, arrow, space, enter, shift or ctrl in melonDS')
    return KEYS[name]


KEYS = load_keys()


class Vnc:
    def __init__(self):
        for _ in range(60):
            try:
                self.s = socket.create_connection(('127.0.0.1', PORT), timeout=10)
                break
            except OSError:
                time.sleep(0.5)
        else:
            raise SystemExit('emulator VNC display did not come up')
        self._read(12)
        self.s.sendall(b'RFB 003.003\n')
        self._read(4)
        self.s.sendall(b'\x01')
        head = self._read(24)
        self.w, self.h = struct.unpack('>HH', head[:4])
        self._read(struct.unpack('>I', head[20:24])[0])
        # 32-bit little-endian BGRX, raw encoding only
        self.s.sendall(struct.pack('>BxxxBBBBHHHBBBxxx', 0, 32, 24, 0, 1, 255, 255, 255, 16, 8, 0))
        self.s.sendall(struct.pack('>BxHi', 2, 1, 0))
        self.fb = bytearray(self.w * self.h * 4)

    def _read(self, n):
        buf = b''
        while len(buf) < n:
            chunk = self.s.recv(n - len(buf))
            if not chunk:
                raise SystemExit('VNC connection closed')
            buf += chunk
        return buf

    def frame(self):
        self.s.sendall(struct.pack('>BBHHHH', 3, 0, 0, 0, self.w, self.h))
        while True:
            kind = self._read(1)[0]
            if kind == 0:
                (count,) = struct.unpack('>xH', self._read(3))
                for _ in range(count):
                    x, y, w, h, enc = struct.unpack('>HHHHi', self._read(12))
                    data = self._read(w * h * 4)
                    for row in range(h):
                        o = ((y + row) * self.w + x) * 4
                        self.fb[o:o + w * 4] = data[row * w * 4:(row + 1) * w * 4]
                return
            elif kind == 2:
                pass
            elif kind == 3:
                (n,) = struct.unpack('>xxxI', self._read(7))
                self._read(n)
            elif kind == 1:
                (n,) = struct.unpack('>xxH', self._read(5)[1:] + b'')
                self._read(n * 6)

    def image(self):
        from PIL import Image
        self.frame()
        return Image.frombuffer('RGBX', (self.w, self.h), bytes(self.fb), 'raw', 'BGRX', 0, 1).convert('RGB')

    def key(self, sym, down):
        self.s.sendall(struct.pack('>BBxxI', 4, 1 if down else 0, sym))

    def pointer(self, x, y, pressed):
        self.s.sendall(struct.pack('>BBHH', 5, 1 if pressed else 0, x, y))


def find_screens(img):
    """Returns (left, top, scale) of the top DS screen inside the window.
    Under the VNC platform plugin melonDS draws both screens unscaled in the
    top-left corner, directly below its menu bar; the bar is the run of light
    rows at the very top."""
    px = img.load()
    # The bar is one flat colour, light or dark with the desktop theme: it ends
    # at the first row that is not that colour.
    bar = px[4, 0]
    top = 0
    while top < 60 and px[4, top] == bar and px[200, top] == px[200, 0]:
        top += 1
    return 0, top, 1.0


def main():
    script = ' '.join(sys.argv[1:])
    os.makedirs(os.path.join(RUN, 'shots'), exist_ok=True)
    env = dict(os.environ, DSQPA=f'vnc:port={PORT}:size=512x808')
    emu = subprocess.Popen([os.path.join(ROOT, 'tools', 'ds', 'run.sh'), '100000'], env=env,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        time.sleep(4)
        vnc = Vnc()
        geom = None

        def to_window(x, y):
            nonlocal geom
            if geom is None:
                geom = find_screens(vnc.image())
            left, top, scale = geom
            return int(left + (x + 0.5) * scale), int(top + (192 + y + 0.5) * scale)

        for cmd in [c.split() for c in script.split(';') if c.strip()]:
            op, args = cmd[0], cmd[1:]
            if op == 'wait':
                time.sleep(float(args[0]))
            elif op == 'shot':
                img = vnc.image()
                if geom is None:
                    geom = find_screens(img)
                left, top, scale = geom
                crop = img.crop((int(left), int(top), int(left + 256 * scale), int(top + 384 * scale)))
                crop.save(os.path.join(RUN, 'shots', args[0] + '.png'))
            elif op == 'key':
                vnc.key(key_for(args[0]), True)
                time.sleep(float(args[1]) if len(args) > 1 else 0.15)
                vnc.key(key_for(args[0]), False)
                time.sleep(0.1)
            elif op == 'state':
                vnc.key(0xffbe + int(args[0]) - 1, True)   # F1..F8: melonDS's "load state" shortcuts
                time.sleep(0.15)
                vnc.key(0xffbe + int(args[0]) - 1, False)
            elif op == 'hold':
                vnc.key(key_for(args[0]), True)
            elif op == 'release':
                vnc.key(key_for(args[0]), False)
            elif op == 'touch':
                x, y = to_window(int(args[0]), int(args[1]))
                vnc.pointer(x, y, True)
                time.sleep(float(args[2]) if len(args) > 2 else 0.15)
                vnc.pointer(x, y, False)
                time.sleep(0.1)
            elif op == 'drag':
                x1, y1 = to_window(int(args[0]), int(args[1]))
                x2, y2 = to_window(int(args[2]), int(args[3]))
                dur = float(args[4]) if len(args) > 4 else 0.5
                vnc.pointer(x1, y1, True)
                for i in range(1, 11):
                    time.sleep(dur / 10)
                    vnc.pointer(x1 + (x2 - x1) * i // 10, y1 + (y2 - y1) * i // 10, True)
                vnc.pointer(x2, y2, False)
            else:
                raise SystemExit('unknown command: ' + op)
    finally:
        if PRIVATE:
            subprocess.run(['pkill', '-KILL', '-f', 'melonDS ' + os.path.join(RUN, 'OptiCraftDS.nds')], stderr=subprocess.DEVNULL)
        else:
            subprocess.run(['flatpak', 'kill', 'net.kuribo64.melonDS'], stderr=subprocess.DEVNULL)
            subprocess.run(['pkill', '-KILL', '-f', 'melonDS ' + os.path.join(ROOT, 'src', 'dsi', 'OptiCraftDS.nds')], stderr=subprocess.DEVNULL)
        emu.terminate()


if __name__ == '__main__':
    main()
