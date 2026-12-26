#!/usr/bin/env python3
"""LAN browser controller; physical keyboard/mouse always take priority."""
import json, os, time, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse
from evdev import UInput, InputDevice, list_devices, ecodes as e

ROOT=Path(__file__).resolve().parent
KEYS={"w":e.KEY_W,"a":e.KEY_A,"s":e.KEY_S,"d":e.KEY_D,"space":e.KEY_SPACE,
"shift":e.KEY_LEFTSHIFT,"ctrl":e.KEY_LEFTCTRL,"e":e.KEY_E,"escape":e.KEY_ESC,
"q":e.KEY_Q,
"1":e.KEY_1,"2":e.KEY_2,"3":e.KEY_3,"4":e.KEY_4,"5":e.KEY_5,"6":e.KEY_6,
"7":e.KEY_7,"8":e.KEY_8,"9":e.KEY_9}
BUTTONS={"left":e.BTN_LEFT,"right":e.BTN_RIGHT,"middle":e.BTN_MIDDLE}
VIRTUAL_NAME="OptiCraft Web Controller"
ui=UInput({e.EV_KEY:list(KEYS.values())+list(BUTTONS.values()),
           e.EV_REL:[e.REL_X,e.REL_Y]},name=VIRTUAL_NAME)
held=set(); input_lock=threading.RLock(); started=time.monotonic()
last_input_activity=started
INPUT_LEASE_SECONDS=3.0

def physical_devices():
    keyboard=False; mouse=False
    for path in list_devices():
        try:
            dev=InputDevice(path)
            if dev.name==VIRTUAL_NAME:
                dev.close(); continue
            caps=dev.capabilities()
            keys=set(caps.get(e.EV_KEY,[])); rel=set(caps.get(e.EV_REL,[]))
            keyboard_signature={e.KEY_W,e.KEY_A,e.KEY_S,e.KEY_D,e.KEY_ENTER,e.KEY_SPACE,e.KEY_LEFTSHIFT}
            if keyboard_signature.issubset(keys): keyboard=True
            if e.BTN_LEFT in keys and e.REL_X in rel and e.REL_Y in rel: mouse=True
            dev.close()
        except OSError:
            continue
    return keyboard,mouse

def input_status():
    keyboard,mouse=physical_devices()
    return {"physicalKeyboard":keyboard,"physicalMouse":mouse,
            "webKeyboardEnabled":not keyboard,"webMouseEnabled":not mouse}

def release():
    # Serialize writes and held-state changes across concurrent touch requests.
    global last_input_activity
    with input_lock:
        for code in tuple(held):
            ui.write(e.EV_KEY,code,0)
        held.clear()
        ui.syn()
        last_input_activity=time.monotonic()

def keepalive():
    global last_input_activity
    with input_lock:
        last_input_activity=time.monotonic()

def release_if_stale(now=None):
    # A dropped browser connection must not leave a movement key held forever.
    with input_lock:
        current=time.monotonic() if now is None else now
        if held and current-last_input_activity > INPUT_LEASE_SECONDS:
            release()
            return True
    return False

def input_watchdog():
    while True:
        time.sleep(0.5)
        release_if_stale()

def emit_key(code,value):
    global last_input_activity
    with input_lock:
        ui.write(e.EV_KEY,code,value)
        ui.syn()
        if value: held.add(code)
        else: held.discard(code)
        last_input_activity=time.monotonic()

def emit_look(dx,dy):
    global last_input_activity
    with input_lock:
        ui.write(e.EV_REL,e.REL_X,max(-120,min(120,dx)))
        ui.write(e.EV_REL,e.REL_Y,max(-120,min(120,dy)))
        ui.syn()
        last_input_activity=time.monotonic()

def running():
    try:
        pid=int(Path("/run/opticraft/game.pid").read_text().strip())
        os.kill(pid,0); return True
    except (OSError,ValueError): return False

class H(BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def reply(self,code,obj,ctype="application/json"):
        b=obj if isinstance(obj,bytes) else json.dumps(obj).encode()
        self.send_response(code); self.send_header("Content-Type",ctype)
        self.send_header("Content-Length",str(len(b))); self.send_header("Cache-Control","no-store")
        self.send_header("X-Content-Type-Options","nosniff"); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        p=urlparse(self.path).path
        if p=="/api/status":
            return self.reply(200,{"ok":True,"gameRunning":running(),
                "uptimeSeconds":int(time.monotonic()-started),**input_status()})
        if p in ("/","/index.html"):
            return self.reply(200,(ROOT/"index.html").read_bytes(),"text/html; charset=utf-8")
        self.reply(404,{"error":"not found"})
    def do_POST(self):
        if urlparse(self.path).path!="/api/input": return self.reply(404,{"error":"not found"})
        try:
            n=int(self.headers.get("Content-Length","0"))
            if n<2 or n>1024: raise ValueError("bad request size")
            d=json.loads(self.rfile.read(n))
            if not isinstance(d,dict): raise ValueError("input must be an object")
            a=d.get("action"); name=d.get("key") or d.get("button")
            if a=="heartbeat":
                physical_keyboard,physical_mouse=physical_devices()
                if physical_keyboard or physical_mouse: release()
                else: keepalive()
                return self.reply(200,{"ok":True})
            physical_keyboard,physical_mouse=physical_devices()
            if a in ("down","up") and name in KEYS:
                if physical_keyboard:
                    release(); return self.reply(409,{"ok":False,"reason":"physical keyboard connected"})
                code=KEYS[name]; value=int(a=="down")
            elif a in ("buttonDown","buttonUp") and name in BUTTONS:
                if physical_mouse:
                    release(); return self.reply(409,{"ok":False,"reason":"physical mouse connected"})
                code=BUTTONS[name]; value=int(a=="buttonDown")
            elif a=="look":
                if physical_mouse:
                    release(); return self.reply(409,{"ok":False,"reason":"physical mouse connected"})
                emit_look(int(d.get("dx",0)),int(d.get("dy",0)))
                return self.reply(200,{"ok":True})
            elif a=="releaseAll":
                release(); return self.reply(200,{"ok":True})
            else: raise ValueError("unsupported input")
            emit_key(code,value)
            self.reply(200,{"ok":True})
        except (ValueError,TypeError,json.JSONDecodeError) as ex:
            self.reply(400,{"error":str(ex)})

def main():
    threading.Thread(target=input_watchdog,daemon=True,name="input-watchdog").start()
    server=ThreadingHTTPServer(("0.0.0.0",int(os.getenv("OPTICRAFT_WEB_PORT","8080"))),H)
    try:
        server.serve_forever()
    finally:
        server.server_close()
        release()
        ui.close()

if __name__=="__main__":
    main()
