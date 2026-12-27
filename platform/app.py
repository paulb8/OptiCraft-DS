"""HTTPS-edge API for OptiCraft cloud accounts and Pi enrollment.

Run behind a reverse proxy that terminates TLS. The proxy must forward traffic
only from trusted local peers; configure the exact browser origin and allowed
Host names in the environment. The WSS relay is process-local and requires one worker.
"""
from __future__ import annotations

import asyncio
import json
import os
import threading
import time
from collections import OrderedDict

from fastapi import FastAPI, HTTPException, Request, Response, WebSocket, WebSocketDisconnect
from fastapi.middleware.trustedhost import TrustedHostMiddleware
from fastapi.responses import JSONResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field

from store import PlatformError, PlatformStore

PUBLIC_ORIGIN = os.environ.get("OPTICRAFT_PUBLIC_ORIGIN", "https://localhost").rstrip("/")
DATABASE = os.environ.get("OPTICRAFT_PLATFORM_DATABASE", "/var/lib/opticraft-platform/platform.sqlite3")
COOKIE_NAME = "opticraft_cloud_session"
COOKIE_PATH = "/v1"
COOKIE_TTL = 12 * 60 * 60

store = PlatformStore(DATABASE)
app = FastAPI(title="OptiCraft Platform API", docs_url=None, redoc_url=None)
allowed_hosts = [host.strip() for host in os.environ.get(
    "OPTICRAFT_ALLOWED_HOSTS", "localhost,127.0.0.1"
).split(",") if host.strip()]
app.add_middleware(TrustedHostMiddleware, allowed_hosts=allowed_hosts)

_rate_lock = threading.Lock()
_rate_buckets: OrderedDict[str, list[float]] = OrderedDict()


class AccountInput(BaseModel):
    email: str = Field(min_length=3, max_length=254)
    password: str = Field(min_length=12, max_length=128)


class EnrollmentClaim(BaseModel):
    code: str = Field(min_length=20, max_length=128)
    deviceId: str = Field(min_length=36, max_length=36)
    name: str = Field(min_length=1, max_length=32)


class RenameDevice(BaseModel):
    name: str = Field(min_length=1, max_length=32)


def client_key(request: Request) -> str:
    # Never trust X-Forwarded-For here. Use the TCP peer address; configure the
    # reverse proxy to connect locally and apply its own edge rate limits too.
    return request.client.host if request.client else "unknown"


def allow_rate(key: str, limit: int, window: int) -> bool:
    now = time.time()
    with _rate_lock:
        for old_key, stamps in tuple(_rate_buckets.items()):
            fresh = [stamp for stamp in stamps if now - stamp < window]
            if fresh:
                _rate_buckets[old_key] = fresh
            else:
                _rate_buckets.pop(old_key, None)
        stamps = _rate_buckets.get(key, [])
        if len(stamps) >= limit:
            return False
        if key not in _rate_buckets and len(_rate_buckets) >= 2048:
            _rate_buckets.popitem(last=False)
        _rate_buckets[key] = stamps + [now]
        _rate_buckets.move_to_end(key)
        return True


def require_browser_origin(request: Request):
    if request.headers.get("origin") != PUBLIC_ORIGIN:
        raise HTTPException(status_code=403, detail="request origin rejected")


def current_account(request: Request) -> str:
    token = request.cookies.get(COOKIE_NAME)
    try:
        return store.account_for_session(token or "")
    except PlatformError:
        raise HTTPException(status_code=401, detail="sign-in required")


def platform_error(exc: PlatformError):
    message = str(exc)
    if message == "account already exists":
        raise HTTPException(status_code=409, detail=message)
    if message in ("device not found", "account not found"):
        raise HTTPException(status_code=404, detail=message)
    raise HTTPException(status_code=400, detail=message)


# Active sockets are process-local. A production deployment must use one
# gateway instance per device connection or add a shared connection broker.
_agent_lock = asyncio.Lock()
_active_agents: dict[str, WebSocket] = {}
_active_controllers: dict[str, tuple[str, WebSocket]] = {}
_allowed_keys = {
    "w", "a", "s", "d", "space", "shift", "ctrl", "e", "escape", "q",
    "1", "2", "3", "4", "5", "6", "7", "8", "9",
}
_allowed_buttons = {"left", "right", "middle"}


def validate_input(payload: dict) -> bool:
    if not isinstance(payload, dict):
        return False
    action = payload.get("action")
    if action in ("down", "up"):
        key = payload.get("key")
        return isinstance(key, str) and key in _allowed_keys
    if action in ("buttonDown", "buttonUp"):
        button = payload.get("button")
        return isinstance(button, str) and button in _allowed_buttons
    if action == "look":
        dx, dy = payload.get("dx"), payload.get("dy")
        return (isinstance(dx, int) and not isinstance(dx, bool)
                and isinstance(dy, int) and not isinstance(dy, bool)
                and -120 <= dx <= 120 and -120 <= dy <= 120)
    return action in ("heartbeat", "releaseAll")


@app.websocket("/v1/agent")
async def agent_socket(websocket: WebSocket):
    # The TLS edge must preserve the secure scheme to the ASGI application.
    if websocket.url.scheme != "wss":
        await websocket.close(code=1008)
        return
    if not allow_rate("agent-auth:" + (websocket.client.host if websocket.client else "unknown"), 60, 60):
        await websocket.close(code=1013)
        return
    try:
        raw_origin = websocket.headers.get("origin")
        if raw_origin not in (None, "null"):
            await websocket.close(code=1008)
            return
        await websocket.accept()
        raw = await asyncio.wait_for(websocket.receive_text(), timeout=10)
        if len(raw) > 1024:
            await websocket.close(code=1009)
            return
        auth = json.loads(raw)
        if not isinstance(auth, dict) or auth.get("type") != "authenticate":
            await websocket.close(code=1008)
            return
        device_id = str(auth.get("deviceId", ""))
        credential = str(auth.get("credential", ""))
        if len(credential) < 32 or not store.authenticate_device(device_id, credential):
            await websocket.close(code=1008)
            return
        async with _agent_lock:
            previous = _active_agents.get(device_id)
            _active_agents[device_id] = websocket
        if previous and previous is not websocket:
            await previous.close(code=4001)
        await websocket.send_json({"type": "authenticated", "deviceId": device_id})
        while True:
            raw = await asyncio.wait_for(websocket.receive_text(), timeout=30)
            if len(raw) > 1024:
                await websocket.close(code=1009)
                break
            message = json.loads(raw)
            if (not isinstance(message, dict) or message.get("type") != "heartbeat"
                    or not isinstance(message.get("gameRunning", False), bool)):
                await websocket.close(code=1008)
                break
            if not store.heartbeat(device_id, credential, message.get("gameRunning", False)):
                await websocket.close(code=4003)
                break
    except (WebSocketDisconnect, ValueError, TypeError, json.JSONDecodeError, TimeoutError):
        pass
    finally:
        device = locals().get("device_id")
        credential_value = locals().get("credential")
        if device and credential_value:
            async with _agent_lock:
                if _active_agents.get(device) is websocket:
                    _active_agents.pop(device, None)
                    store.disconnect_device(device, credential_value)
                    controller_sockets = [
                        sock for controller_device, sock in _active_controllers.values()
                        if controller_device == device
                    ]
                    for sock in controller_sockets:
                        try:
                            await sock.send_json({"type": "deviceDisconnected"})
                        except Exception:
                            pass


@app.websocket("/v1/controller/{session_id}")
async def controller_socket(websocket: WebSocket, session_id: str):
    if websocket.url.scheme != "wss" or websocket.headers.get("origin") != PUBLIC_ORIGIN:
        await websocket.close(code=1008)
        return
    peer = websocket.client.host if websocket.client else "unknown"
    if not allow_rate("controller-auth:" + peer, 30, 60):
        await websocket.close(code=1013)
        return
    browser_token = websocket.cookies.get(COOKIE_NAME, "")
    try:
        account_id = store.account_for_session(browser_token)
    except PlatformError:
        await websocket.close(code=1008)
        return
    await websocket.accept()
    device_id = None
    try:
        raw = await asyncio.wait_for(websocket.receive_text(), timeout=10)
        if len(raw) > 1024:
            await websocket.close(code=1009)
            return
        auth = json.loads(raw)
        if not isinstance(auth, dict) or auth.get("type") != "authenticate":
            await websocket.close(code=1008)
            return
        controller_token = str(auth.get("controllerToken", ""))
        try:
            device_id = store.controller_device_for_session(account_id, session_id, controller_token)
        except PlatformError:
            await websocket.close(code=1008)
            return
        if not allow_rate("controller-connect:" + session_id, 6, 60):
            await websocket.close(code=1013)
            return
        async with _agent_lock:
            agent = _active_agents.get(device_id)
            previous_controller = _active_controllers.get(session_id)
            _active_controllers[session_id] = (device_id, websocket)
        if previous_controller and previous_controller[1] is not websocket:
            try:
                await previous_controller[1].close(code=4001)
            except Exception:
                pass
        if agent is None:
            await websocket.send_json({"type": "deviceOffline"})
            await websocket.close(code=1013)
            return
        await websocket.send_json({"type": "connected", "deviceId": device_id})
        sequence = 0
        while True:
            raw = await asyncio.wait_for(websocket.receive_text(), timeout=30)
            if len(raw) > 1024:
                await websocket.close(code=1009)
                break
            payload = json.loads(raw)
            if not isinstance(payload, dict) or payload.get("type") != "input":
                await websocket.close(code=1008)
                break
            try:
                if (store.account_for_session(browser_token) != account_id
                        or store.controller_device_for_session(
                            account_id, session_id, controller_token
                        ) != device_id):
                    await websocket.close(code=4003)
                    break
            except PlatformError:
                await websocket.close(code=4003)
                break
            number = payload.get("sequence")
            command = payload.get("input")
            if (not isinstance(number, int) or isinstance(number, bool)
                    or number <= sequence or not isinstance(command, dict)
                    or not validate_input(command)):
                await websocket.close(code=1008)
                break
            if not allow_rate("controller-input:" + session_id, 120, 1):
                await websocket.close(code=1013)
                break
            sequence = number
            async with _agent_lock:
                agent = _active_agents.get(device_id)
            if agent is None:
                await websocket.send_json({"type": "deviceDisconnected"})
                break
            await agent.send_json({
                "type": "input", "sessionId": session_id,
                "sequence": sequence, "input": command,
            })
    except (WebSocketDisconnect, ValueError, TypeError, json.JSONDecodeError, TimeoutError):
        pass
    finally:
        async with _agent_lock:
            owns_lease = _active_controllers.get(session_id) == (device_id, websocket)
            if owns_lease:
                _active_controllers.pop(session_id, None)
            agent = _active_agents.get(device_id) if device_id and owns_lease else None
        if agent is not None:
            try:
                await agent.send_json({
                    "type": "input", "sessionId": session_id,
                    "sequence": 2**63 - 1, "input": {"action": "releaseAll"},
                })
                await agent.send_json({
                    "type": "controllerDisconnected", "sessionId": session_id,
                })
            except Exception:
                pass


@app.middleware("http")
async def require_https(request: Request, call_next):
    if request.url.path.startswith("/v1/") and request.url.scheme != "https":
        return JSONResponse({"detail": "HTTPS is required"}, status_code=400)
    return await call_next(request)


@app.get("/healthz")
def health():
    return {"ok": True}


@app.post("/v1/accounts", status_code=201)
def register(payload: AccountInput, request: Request, response: Response):
    require_browser_origin(request)
    if not allow_rate("register:" + client_key(request), 3, 3600):
        raise HTTPException(status_code=429, detail="too many requests")
    try:
        account_id = store.create_account(payload.email, payload.password)
        token = store.create_browser_session(account_id)
    except PlatformError as exc:
        platform_error(exc)
    response.set_cookie(
        COOKIE_NAME, token, max_age=COOKIE_TTL, path=COOKIE_PATH,
        secure=True, httponly=True, samesite="strict",
    )
    return {"accountId": account_id}


@app.post("/v1/login")
def login(payload: AccountInput, request: Request, response: Response):
    require_browser_origin(request)
    key = "login:" + client_key(request)
    if not allow_rate(key, 6, 60):
        raise HTTPException(status_code=429, detail="too many requests")
    try:
        account_id = store.authenticate(payload.email, payload.password)
        token = store.create_browser_session(account_id)
    except PlatformError:
        # Do not reveal whether the email address exists.
        raise HTTPException(status_code=401, detail="invalid email or password")
    response.set_cookie(
        COOKIE_NAME, token, max_age=COOKIE_TTL, path=COOKIE_PATH,
        secure=True, httponly=True, samesite="strict",
    )
    return {"accountId": account_id}


@app.post("/v1/logout")
def logout(request: Request, response: Response):
    require_browser_origin(request)
    token = request.cookies.get(COOKIE_NAME, "")
    store.revoke_browser_session(token)
    response.delete_cookie(COOKIE_NAME, path=COOKIE_PATH, secure=True,
                           httponly=True, samesite="strict")
    return {"ok": True}


@app.get("/v1/devices")
def devices(request: Request):
    account_id = current_account(request)
    return {"devices": store.list_devices(account_id)}


@app.post("/v1/enrollments", status_code=201)
def create_enrollment(request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    if not allow_rate("enroll:" + account_id, 10, 3600):
        raise HTTPException(status_code=429, detail="too many requests")
    try:
        code = store.create_enrollment(account_id)
    except PlatformError as exc:
        platform_error(exc)
    return {"code": code, "expiresInSeconds": 600}


@app.post("/v1/devices/claim", status_code=201)
def claim_device(payload: EnrollmentClaim, request: Request):
    if not allow_rate("claim:" + client_key(request), 12, 60):
        raise HTTPException(status_code=429, detail="too many requests")
    try:
        credential = store.claim_device(payload.code, payload.deviceId, payload.name)
    except PlatformError as exc:
        platform_error(exc)
    # This is the only response containing the raw per-device credential.
    return {"deviceId": payload.deviceId, "credential": credential}


@app.patch("/v1/devices/{device_id}")
def rename_device(device_id: str, payload: RenameDevice, request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    try:
        store.rename_device(account_id, device_id, payload.name)
    except PlatformError as exc:
        platform_error(exc)
    return {"ok": True}


@app.delete("/v1/devices/{device_id}")
async def revoke_device(device_id: str, request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    try:
        store.revoke_device(account_id, device_id)
    except PlatformError as exc:
        platform_error(exc)
    async with _agent_lock:
        agent = _active_agents.pop(device_id, None)
        controllers = [
            (sid, sock) for sid, (target_device, sock) in _active_controllers.items()
            if target_device == device_id
        ]
        for sid, sock in controllers:
            _active_controllers.pop(sid, None)
    for sid, sock in controllers:
        try:
            await sock.close(code=4003)
        except Exception:
            pass
    if agent is not None:
        try:
            await agent.close(code=4003)
        except Exception:
            pass
    return {"ok": True}


@app.post("/v1/devices/{device_id}/sessions", status_code=201)
async def create_controller_session(device_id: str, request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    previous_id = store.current_controller_session_id(account_id, device_id)
    try:
        session_id, token = store.create_controller_session(account_id, device_id)
    except PlatformError as exc:
        platform_error(exc)
    # Creating a new lease deliberately hands off control from the old browser.
    if previous_id:
        async with _agent_lock:
            previous = _active_controllers.get(previous_id)
        if previous:
            try:
                await previous[1].close(code=4001)
            except Exception:
                pass
    # The controller token is returned once and must remain in browser memory,
    # never in a URL, persistent storage, or application logs.
    return {"sessionId": session_id, "controllerToken": token}


@app.delete("/v1/sessions/{session_id}")
async def revoke_controller_session(session_id: str, request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    store.revoke_controller_session(account_id, session_id)
    async with _agent_lock:
        active = _active_controllers.get(session_id)
    if active:
        try:
            await active[1].close(code=4003)
        except Exception:
            pass

    return {"ok": True}


# Serve the dashboard and controller from the same HTTPS origin as the API.
# The reverse proxy terminates TLS; no cross-origin API configuration is needed.
_web_root = os.environ.get("OPTICRAFT_WEB_ROOT")
if not _web_root:
    _web_root = os.path.join(os.path.dirname(__file__), "website")
    if not os.path.isdir(_web_root):
        _web_root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "website"))
app.mount("/", StaticFiles(directory=_web_root, html=True), name="website")
