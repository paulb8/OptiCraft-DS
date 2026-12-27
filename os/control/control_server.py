#!/usr/bin/env python3
"""LAN browser controller; physical keyboard/mouse always take priority."""
import json, os, time, threading, socket, uuid, hashlib, hmac, secrets, ipaddress, tempfile, stat
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse
from evdev import UInput, InputDevice, list_devices, ecodes as e

ROOT=Path(__file__).resolve().parent
DISCOVERY_PORT=45821
DEVICE_ID_FILE=Path(os.getenv("OPTICRAFT_DEVICE_ID_FILE", "/var/lib/opticraft/device-id"))
DEVICE_PORT=int(os.getenv("OPTICRAFT_WEB_PORT","8080"))
DISCOVERY_MAGIC="OPTICRAFT_DISCOVER_V1"
GAME_PID_FILE=Path(os.getenv("OPTICRAFT_GAME_PID_FILE","/run/opticraft/game.pid"))
GAME_EXECUTABLE=Path(os.getenv("OPTICRAFT_GAME_EXECUTABLE","/opt/opticraft/bin/OptiCraft"))

def load_or_create_device_id(path):
    """Load a stable UUID, creating it once without silently changing identity."""
    path=Path(path)
    try:
        path.parent.mkdir(parents=True,exist_ok=True,mode=0o700)
        if path.parent.is_symlink():
            raise RuntimeError("device identity directory must not be a symbolic link")
        path.parent.chmod(0o700)
        if path.is_symlink():
            raise RuntimeError("device identity file must not be a symbolic link")
        try:
            info=path.lstat()
            if not stat.S_ISREG(info.st_mode):
                raise RuntimeError("device identity must be a regular file")
            value=path.read_text().strip()
        except FileNotFoundError:
            value=""
        if value:
            parsed=uuid.UUID(value)
            if str(parsed)!=value.lower():
                raise ValueError("device identity is not a canonical UUID")
            path.chmod(0o600)
            return str(parsed)
        value=str(uuid.uuid4())
        # O_EXCL prevents two simultaneous first boots from overwriting each other.
        try:
            fd=os.open(str(path),os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600)
        except FileExistsError:
            existing=path.read_text().strip()
            parsed=uuid.UUID(existing)
            if str(parsed)!=existing.lower():
                raise ValueError("device identity is not a canonical UUID")
            path.chmod(0o600)
            return str(parsed)
        with os.fdopen(fd,"w") as identity_file:
            identity_file.write(value+"\n")
            identity_file.flush()
            os.fsync(identity_file.fileno())
        return value
    except (OSError,ValueError) as ex:
        raise RuntimeError("Cannot safely load or persist the OptiCraft device ID at "+str(path)) from ex

def device_id():
    return load_or_create_device_id(DEVICE_ID_FILE)

DEVICE_ID=device_id()
DEVICE_NAME=os.getenv("OPTICRAFT_DEVICE_NAME") or socket.gethostname()

SETTINGS_FILE=Path(os.getenv("OPTICRAFT_SETTINGS_FILE", "/var/lib/opticraft/settings.json"))
AGENT_CREDENTIAL_FILE=Path(os.getenv("OPTICRAFT_AGENT_CREDENTIAL_FILE", "/var/lib/opticraft/device-credential"))
SESSION_TTL=43200
sessions={}
login_attempts={}
auth_lock=threading.RLock()
# Only one browser may control this Pi at a time. The short lease expires
# automatically if the controlling tab or network disappears.
controller_token=None
controller_lease_until=0.0
CONTROLLER_LEASE_SECONDS=5.0
agent_lock=threading.RLock()
agent_session_id=None
agent_last_sequence=0

def claim_controller(token, now=None):
    global controller_token,controller_lease_until
    current=time.time() if now is None else now
    with auth_lock:
        if controller_token and controller_lease_until<=current:
            controller_token=None
        if controller_token not in (None,token):
            return False
        controller_token=token
        controller_lease_until=current+CONTROLLER_LEASE_SECONDS
        return True

def release_controller(token):
    global controller_token,controller_lease_until
    with auth_lock:
        if token and controller_token==token:
            controller_token=None
            controller_lease_until=0.0
            return True
    return False

def load_settings():
    defaults={"name":DEVICE_NAME,"passwordSalt":"","passwordHash":""}
    try:
        data=json.loads(SETTINGS_FILE.read_text())
        if isinstance(data,dict):
            for key in defaults:
                if isinstance(data.get(key),str): defaults[key]=data[key]
    except (OSError,ValueError,TypeError):
        pass
    return defaults

def save_settings(settings):
    """Atomically persist settings without sharing a predictable temp filename."""
    SETTINGS_FILE.parent.mkdir(parents=True,exist_ok=True)
    fd,temp_name=tempfile.mkstemp(prefix=SETTINGS_FILE.name+".",suffix=".tmp",
                                  dir=str(SETTINGS_FILE.parent))
    try:
        os.fchmod(fd,0o600)
        with os.fdopen(fd,"w",encoding="utf-8") as temp:
            temp.write(json.dumps(settings))
            temp.flush()
            os.fsync(temp.fileno())
        os.replace(temp_name,SETTINGS_FILE)
        SETTINGS_FILE.chmod(0o600)
        # Persist the directory entry too, so a power loss cannot lose the rename.
        directory_fd=os.open(str(SETTINGS_FILE.parent),os.O_RDONLY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
    finally:
        try:
            os.unlink(temp_name)
        except FileNotFoundError:
            pass

def device_name():
    return load_settings()["name"] or DEVICE_NAME

def password_hash(password,salt):
    return hashlib.pbkdf2_hmac("sha256",password.encode("utf-8"),salt,240000).hex()

def password_configured():
    return bool(load_settings()["passwordHash"])

def verify_password(password):
    settings=load_settings()
    if not settings["passwordHash"] or not settings["passwordSalt"]: return False
    try: candidate=password_hash(password,bytes.fromhex(settings["passwordSalt"]))
    except (ValueError,TypeError): return False
    return hmac.compare_digest(candidate,settings["passwordHash"])

def record_login_attempt(address, now=None):
    """Rate-limit by source IP while bounding memory under address churn."""
    current=time.time() if now is None else now
    with auth_lock:
        for key, stamps in tuple(login_attempts.items()):
            fresh=[stamp for stamp in stamps if current-stamp<60]
            if fresh:
                login_attempts[key]=fresh
            else:
                login_attempts.pop(key,None)
        recent=login_attempts.get(address,[])
        if len(recent)>=6:
            return False
        if address not in login_attempts and len(login_attempts)>=1024:
            # Ordered dictionaries make this a deterministic oldest-entry eviction.
            login_attempts.pop(next(iter(login_attempts)))
        login_attempts[address]=recent+[current]
        return True

def clear_login_attempts(address):
    with auth_lock:
        login_attempts.pop(address,None)

def session_token(headers):
    from http.cookies import SimpleCookie
    cookie=SimpleCookie()
    try: cookie.load(headers.get("Cookie",""))
    except Exception: return None
    morsel=cookie.get("opticraft_session")
    token=morsel.value if morsel else None
    if not token: return None
    with auth_lock:
        expiry=sessions.get(token,0)
        if expiry<time.time():
            sessions.pop(token,None)
            return None
        sessions[token]=time.time()+SESSION_TTL
        return token

def request_json(handler,limit=2048):
    size=int(handler.headers.get("Content-Length","0"))
    if size<2 or size>limit: raise ValueError("bad request size")
    data=json.loads(handler.rfile.read(size))
    if not isinstance(data,dict): raise ValueError("request must be an object")
    return data

def local_ip():
    probe=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    try:
        probe.connect(("255.255.255.255",DISCOVERY_PORT))
        return probe.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        probe.close()

def discovery_responder():
    sock=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
    sock.bind(("",DISCOVERY_PORT))
    while True:
        packet,peer=sock.recvfrom(512)
        try:
            request=json.loads(packet.decode("utf-8"))
            if request.get("magic")!=DISCOVERY_MAGIC: continue
            reply={"magic":DISCOVERY_MAGIC,"nonce":request.get("nonce"),
                   "deviceId":DEVICE_ID,"name":device_name(),
                   "ip":local_ip(),"port":DEVICE_PORT}
            sock.sendto(json.dumps(reply).encode("utf-8"),peer)
        except (ValueError,UnicodeDecodeError,OSError,AttributeError):
            continue

def valid_discovery_reply(item, peer_ip, nonce):
    """Accept only well-formed replies from private IPv4 LAN peers."""
    if not isinstance(item,dict): return False
    if item.get("magic")!=DISCOVERY_MAGIC or item.get("nonce")!=nonce: return False
    device=item.get("deviceId")
    name=item.get("name")
    port=item.get("port")
    try:
        parsed=uuid.UUID(device)
        address=ipaddress.ip_address(peer_ip)
    except (ValueError,TypeError,AttributeError):
        return False
    if str(parsed)!=device.lower() or address.version!=4: return False
    private_ranges=(
        ipaddress.ip_network("10.0.0.0/8"),
        ipaddress.ip_network("172.16.0.0/12"),
        ipaddress.ip_network("192.168.0.0/16"),
        ipaddress.ip_network("169.254.0.0/16"),
    )
    if not any(address in network for network in private_ranges): return False
    if not isinstance(name,str) or not name.strip() or len(name)>32: return False
    if isinstance(port,bool) or not isinstance(port,int) or not 1<=port<=65535: return False
    return True

def discover_devices():
    nonce=str(uuid.uuid4())
    request={"magic":DISCOVERY_MAGIC,"nonce":nonce}
    found={DEVICE_ID:{"deviceId":DEVICE_ID,"name":device_name(),
                      "ip":local_ip(),"port":DEVICE_PORT}}
    sock=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    try:
        sock.setsockopt(socket.SOL_SOCKET,socket.SO_BROADCAST,1)
        sock.settimeout(0.18)
        sock.sendto(json.dumps(request).encode("utf-8"),("255.255.255.255",DISCOVERY_PORT))
        deadline=time.monotonic()+0.9
        while time.monotonic()<deadline:
            try: packet,peer=sock.recvfrom(1024)
            except socket.timeout: break
            try:
                item=json.loads(packet.decode("utf-8"))
                if valid_discovery_reply(item,peer[0],nonce):
                    item["ip"]=peer[0]
                    found[item["deviceId"]]=item
            except (ValueError,UnicodeDecodeError,KeyError):
                continue
    finally:
        sock.close()
    return sorted(found.values(),key=lambda item:item["name"].lower())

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

def process_is_game(pid, proc_root=Path("/proc"), executable=None):
    """Reject reused/stale PID files unless /proc identifies the actual game binary."""
    executable=GAME_EXECUTABLE if executable is None else executable
    try:
        actual=os.readlink(str(Path(proc_root)/str(pid)/"exe"))
    except OSError:
        return False
    if actual.endswith(" (deleted)"):
        return False
    return os.path.realpath(actual)==os.path.realpath(str(executable))

def running():
    try:
        pid=int(GAME_PID_FILE.read_text().strip())
        if pid<=1:
            return False
        os.kill(pid,0)
        return process_is_game(pid)
    except (OSError,ValueError):
        return False

def apply_agent_input(session_id, sequence, command, peer_ip, credential):
    """Accept only authenticated loopback-agent input with monotonic sequencing."""
    global agent_session_id,agent_last_sequence
    try:
        if not ipaddress.ip_address(peer_ip).is_loopback:
            return 403, "agent endpoint is loopback-only"
    except ValueError:
        return 403, "agent endpoint is loopback-only"
    try:
        if str(uuid.UUID(session_id))!=session_id:
            return 400, "invalid session ID"
    except (ValueError,TypeError,AttributeError):
        return 400, "invalid session ID"
    credential_fd=None
    try:
        credential_fd=os.open(
            str(AGENT_CREDENTIAL_FILE),
            os.O_RDONLY | getattr(os,"O_NOFOLLOW",0)
        )
        credential_info=os.fstat(credential_fd)
        if (not stat.S_ISREG(credential_info.st_mode)
                or stat.S_IMODE(credential_info.st_mode) & 0o077):
            return 503, "agent credential file permissions are not safe"
        with os.fdopen(credential_fd,"r",encoding="utf-8") as credential_file:
            credential_fd=None
            expected=credential_file.read().strip()
    except OSError:
        return 503, "agent is not enrolled"
    finally:
        if credential_fd is not None:
            os.close(credential_fd)
    if not expected or not hmac.compare_digest(expected,credential):
        return 401, "agent authentication failed"
    if isinstance(sequence,bool) or not isinstance(sequence,int) or sequence<1:
        return 400, "invalid sequence"
    if not isinstance(command,dict):
        return 400, "invalid command"
    action=command.get("action")
    token="agent:"+session_id
    with agent_lock:
        if agent_session_id!=session_id:
            if agent_session_id:
                release_controller("agent:"+agent_session_id)
            release()
            agent_session_id=session_id
            agent_last_sequence=0
        if sequence<=agent_last_sequence:
            return 409, "stale input sequence"
        if not claim_controller(token):
            return 409, "another controller is active"
        agent_last_sequence=sequence
        if action=="heartbeat":
            physical_keyboard,physical_mouse=physical_devices()
            if physical_keyboard or physical_mouse:
                release()
            else:
                keepalive()
            return 200, "ok"
        if action=="releaseAll":
            release()
            release_controller(token)
            return 200, "ok"
        physical_keyboard,physical_mouse=physical_devices()
        name=command.get("key") or command.get("button")
        if action in ("down","up") and name in KEYS:
            if physical_keyboard:
                release()
                return 409, "physical keyboard connected"
            emit_key(KEYS[name],int(action=="down"))
            return 200, "ok"
        if action in ("buttonDown","buttonUp") and name in BUTTONS:
            if physical_mouse:
                release()
                return 409, "physical mouse connected"
            emit_key(BUTTONS[name],int(action=="buttonDown"))
            return 200, "ok"
        if action=="look":
            dx,dy=command.get("dx",0),command.get("dy",0)
            if (physical_mouse or isinstance(dx,bool) or isinstance(dy,bool)
                    or not isinstance(dx,int) or not isinstance(dy,int)
                    or not -120<=dx<=120 or not -120<=dy<=120):
                release()
                return 409 if physical_mouse else 400, "invalid or unavailable mouse input"
            emit_look(dx,dy)
            return 200, "ok"
        return 400, "unsupported input"


class H(BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def reply(self,code,obj,ctype="application/json",headers=None):
        b=obj if isinstance(obj,bytes) else json.dumps(obj).encode()
        self.send_response(code); self.send_header("Content-Type",ctype)
        self.send_header("Content-Length",str(len(b))); self.send_header("Cache-Control","no-store")
        self.send_header("X-Content-Type-Options","nosniff")
        self.send_header("X-Frame-Options","DENY")
        self.send_header("Content-Security-Policy",
            "default-src 'self'; script-src 'self' 'unsafe-inline'; "
            "style-src 'self' 'unsafe-inline'; img-src 'self' data:; "
            "connect-src 'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'")
        self.send_header("Referrer-Policy","no-referrer")
        self.send_header("Permissions-Policy","camera=(), microphone=(), geolocation=()")
        for key,value in (headers or {}).items(): self.send_header(key,value)
        self.end_headers(); self.wfile.write(b)
    def authenticated(self):
        return session_token(self.headers) is not None
    def origin_allowed(self):
        # Browser state-changing requests must originate from this exact local
        # controller origin. Missing Origin remains supported for CLI clients.
        origin=self.headers.get("Origin")
        if not origin: return True
        host=self.headers.get("Host","")
        try:
            parsed=urlparse(origin)
            # An Origin is an origin tuple, never a URL with a path, query,
            # fragment, credentials, or an invalid port.
            if parsed.port is not None and not 1<=parsed.port<=65535:
                return False
            return (parsed.scheme=="http" and bool(host) and
                    parsed.netloc.casefold()==host.casefold() and
                    origin.casefold()==("http://"+host).casefold() and
                    not parsed.username and not parsed.password and
                    not parsed.path and not parsed.params and
                    not parsed.query and not parsed.fragment)
        except ValueError:
            return False
    def redirect(self,path):
        return self.reply(303,b"","text/plain; charset=utf-8",{"Location":path})
    def do_GET(self):
        p=urlparse(self.path).path
        if p in ("/","/index.html","/connect"):
            return self.reply(200,(ROOT/"connect.html").read_bytes(),"text/html; charset=utf-8")
        if p=="/api/devices":
            return self.reply(200,{"ok":True,"devices":discover_devices()})
        if p=="/settings":
            if password_configured() and not self.authenticated(): return self.redirect("/login?next=/settings")
            return self.reply(200,(ROOT/"settings.html").read_bytes(),"text/html; charset=utf-8")
        if p=="/login":
            return self.reply(200,(ROOT/"login.html").read_bytes(),"text/html; charset=utf-8")
        if p in ("/controller","/device/"+DEVICE_ID):
            if not password_configured(): return self.redirect("/settings")
            if not self.authenticated(): return self.redirect("/login")
            return self.reply(200,(ROOT/"index.html").read_bytes(),"text/html; charset=utf-8")
        if p in ("/api/status","/api/settings"):
            if password_configured() and not self.authenticated():
                return self.reply(401,{"ok":False,"error":"pairing required"})
            if p=="/api/status":
                return self.reply(200,{"ok":True,"deviceId":DEVICE_ID,"deviceName":device_name(),
                    "gameRunning":running(),"uptimeSeconds":int(time.monotonic()-started),**input_status()})
            settings=load_settings()
            return self.reply(200,{"ok":True,"name":settings["name"],"passwordConfigured":bool(settings["passwordHash"])})
        return self.reply(404,{"error":"not found"})
    def do_POST(self):
        p=urlparse(self.path).path
        if not self.origin_allowed():
            return self.reply(403,{"ok":False,"error":"cross-origin request blocked"})
        if p=="/internal/agent-input":
            try:
                data=request_json(self,1024)
                status,message=apply_agent_input(
                    str(data.get("sessionId","")),data.get("sequence"),data.get("input"),
                    self.client_address[0],self.headers.get("X-OptiCraft-Agent-Token",""))
                return self.reply(status,{"ok":status==200,"error":message if status!=200 else None})
            except (ValueError,TypeError,json.JSONDecodeError) as ex:
                return self.reply(400,{"ok":False,"error":str(ex)})
        if p=="/api/login":
            try:
                data=request_json(self)
                address=self.client_address[0]
                now=time.time()
                if not record_login_attempt(address,now):
                    return self.reply(429,{"ok":False,"error":"too many attempts; wait one minute"})
                if not verify_password(str(data.get("password",""))):
                    return self.reply(401,{"ok":False,"error":"Incorrect password"})
                token=secrets.token_urlsafe(32)
                with auth_lock: sessions[token]=now+SESSION_TTL
                clear_login_attempts(address)
                cookie="opticraft_session="+token+"; HttpOnly; SameSite=Strict; Path=/; Max-Age="+str(SESSION_TTL)
                return self.reply(200,{"ok":True},"application/json",{"Set-Cookie":cookie})
            except (ValueError,TypeError,json.JSONDecodeError) as ex:
                return self.reply(400,{"ok":False,"error":str(ex)})
        if p=="/api/settings":
            try:
                data=request_json(self)
                settings=load_settings()
                if settings["passwordHash"] and not self.authenticated():
                    return self.reply(401,{"ok":False,"error":"authentication required"})
                name=str(data.get("name",settings["name"])).strip()
                if not name or len(name)>32: raise ValueError("Pi name must be 1–32 characters")
                settings["name"]=name
                new_password=str(data.get("newPassword",""))
                if new_password:
                    if len(new_password)<8 or len(new_password)>128:
                        raise ValueError("Password must be 8–128 characters")
                    salt=secrets.token_bytes(16)
                    settings["passwordSalt"]=salt.hex()
                    settings["passwordHash"]=password_hash(new_password,salt)
                    # A password change revokes every other browser session.
                    # Keep only the session that performed the change.
                    current_token=session_token(self.headers)
                    with auth_lock:
                        sessions.clear()
                        if current_token:
                            sessions[current_token]=time.time()+SESSION_TTL
                elif not settings["passwordHash"]:
                    raise ValueError("Set a password of at least 8 characters to finish setup")
                save_settings(settings)
                return self.reply(200,{"ok":True,"name":settings["name"],"passwordConfigured":True})
            except (ValueError,TypeError,json.JSONDecodeError,OSError) as ex:
                return self.reply(400,{"ok":False,"error":str(ex)})
        if p=="/api/logout":
            token=session_token(self.headers)
            if token:
                with auth_lock: sessions.pop(token,None)
                # End the exclusive controller lease and release its held keys.
                if release_controller(token):
                    release()
            return self.reply(200,{"ok":True},"application/json",
                {"Set-Cookie":"opticraft_session=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0"})
        if p!="/api/input": return self.reply(404,{"error":"not found"})
        if not password_configured():
            return self.reply(401,{"ok":False,"error":"pairing required"})
        token=session_token(self.headers)
        if not token:
            return self.reply(401,{"ok":False,"error":"pairing required"})
        if not claim_controller(token):
            return self.reply(409,{"ok":False,"error":"another browser is controlling this Pi"})
        try:
            d=request_json(self,1024)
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
    threading.Thread(target=discovery_responder,daemon=True,name="lan-discovery").start()
    server=ThreadingHTTPServer(("0.0.0.0",DEVICE_PORT),H)
    try:
        server.serve_forever()
    finally:
        server.server_close()
        release()
        ui.close()

if __name__=="__main__":
    main()
