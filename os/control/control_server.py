#!/usr/bin/env python3
"""LAN browser controller. SDL receives events from this virtual keyboard/mouse."""
import json, os, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse
from evdev import UInput, ecodes as e

ROOT=Path(__file__).resolve().parent
KEYS={"w":e.KEY_W,"a":e.KEY_A,"s":e.KEY_S,"d":e.KEY_D,"space":e.KEY_SPACE,
"shift":e.KEY_LEFTSHIFT,"ctrl":e.KEY_LEFTCTRL,"e":e.KEY_E,"escape":e.KEY_ESC,
"1":e.KEY_1,"2":e.KEY_2,"3":e.KEY_3,"4":e.KEY_4,"5":e.KEY_5,"6":e.KEY_6,
"7":e.KEY_7,"8":e.KEY_8,"9":e.KEY_9}
BUTTONS={"left":e.BTN_LEFT,"right":e.BTN_RIGHT,"middle":e.BTN_MIDDLE}
ui=UInput({e.EV_KEY:list(KEYS.values())+list(BUTTONS.values()),
           e.EV_REL:[e.REL_X,e.REL_Y]},name="OptiCraft Web Controller")
held=set(); started=time.monotonic()
def release():
 for code in tuple(held):
  ui.write(e.EV_KEY,code,0); held.discard(code)
 ui.syn()
def running():
 try:
  pid=int(Path("/run/opticraft/game.pid").read_text().strip()); os.kill(pid,0); return True
 except (OSError,ValueError): return False
class H(BaseHTTPRequestHandler):
 def log_message(self,*args): pass
 def reply(self,code,obj,ctype="application/json"):
  b=obj if isinstance(obj,bytes) else json.dumps(obj).encode()
  self.send_response(code); self.send_header("Content-Type",ctype); self.send_header("Content-Length",str(len(b)))
  self.send_header("Cache-Control","no-store"); self.send_header("X-Content-Type-Options","nosniff"); self.end_headers(); self.wfile.write(b)
 def do_GET(self):
  p=urlparse(self.path).path
  if p=="/api/status": return self.reply(200,{"ok":True,"gameRunning":running(),"uptimeSeconds":int(time.monotonic()-started)})
  if p in ("/","/index.html"): return self.reply(200,(ROOT/"index.html").read_bytes(),"text/html; charset=utf-8")
  self.reply(404,{"error":"not found"})
 def do_POST(self):
  if urlparse(self.path).path!="/api/input": return self.reply(404,{"error":"not found"})
  try:
   n=int(self.headers.get("Content-Length","0"))
   if n<2 or n>1024: raise ValueError("bad request size")
   d=json.loads(self.rfile.read(n)); a=d.get("action"); name=d.get("key") or d.get("button")
   if a in ("down","up") and name in KEYS: code=KEYS[name]; value=int(a=="down")
   elif a in ("buttonDown","buttonUp") and name in BUTTONS: code=BUTTONS[name]; value=int(a=="buttonDown")
   elif a=="look":
    ui.write(e.EV_REL,e.REL_X,max(-120,min(120,int(d.get("dx",0)))))
    ui.write(e.EV_REL,e.REL_Y,max(-120,min(120,int(d.get("dy",0))))); ui.syn()
    return self.reply(200,{"ok":True})
   elif a=="releaseAll": release(); return self.reply(200,{"ok":True})
   else: raise ValueError("unsupported input")
   ui.write(e.EV_KEY,code,value); ui.syn()
   if value: held.add(code)
   else: held.discard(code)
   self.reply(200,{"ok":True})
  except (ValueError,TypeError,json.JSONDecodeError) as ex: self.reply(400,{"error":str(ex)})
try: ThreadingHTTPServer(("0.0.0.0",int(os.getenv("OPTICRAFT_WEB_PORT","8080"))),H).serve_forever()
finally: release(); ui.close()
