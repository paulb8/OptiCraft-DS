"""HTTPS-edge API for OptiCraft cloud accounts and Pi enrollment.

Run behind a reverse proxy that terminates TLS. The proxy must forward traffic
only from trusted local peers; configure the exact browser origin and allowed
Host names in the environment. This module does not yet implement the WSS relay.
"""
from __future__ import annotations

import os
import threading
import time
from collections import OrderedDict
from pathlib import Path

from fastapi import FastAPI, HTTPException, Request, Response
from fastapi.middleware.trustedhost import TrustedHostMiddleware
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


class CreateControllerSession(BaseModel):
    pass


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
def revoke_device(device_id: str, request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    try:
        store.revoke_device(account_id, device_id)
    except PlatformError as exc:
        platform_error(exc)
    return {"ok": True}


@app.post("/v1/devices/{device_id}/sessions", status_code=201)
def create_controller_session(device_id: str, request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    try:
        session_id, token = store.create_controller_session(account_id, device_id)
    except PlatformError as exc:
        platform_error(exc)
    # The controller token is returned once and must remain in browser memory,
    # never in a URL, persistent storage, or application logs.
    return {"sessionId": session_id, "controllerToken": token}


@app.delete("/v1/sessions/{session_id}")
def revoke_controller_session(session_id: str, request: Request):
    require_browser_origin(request)
    account_id = current_account(request)
    store.revoke_controller_session(account_id, session_id)
    return {"ok": True}
