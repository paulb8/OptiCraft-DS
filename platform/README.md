# OptiCraft cloud platform core

This directory is the first server-side building block for the unified multi-Pi
platform. It is intentionally separate from the Pi's local HTTP controller.

## What is implemented

`store.py` provides transactional SQLite operations for:

- account creation and password verification (PBKDF2-HMAC-SHA256; only salted
  password hashes are stored);
- opaque, hashed browser sessions with a 12-hour expiry and revocation;
- short-lived, one-time enrollment codes (10 minutes);
- unique device ownership and per-device random credentials (only SHA-256
  credential hashes are stored);
- account-scoped device listing, renaming, and revocation;
- device presence with a 30-second stale threshold;
- per-device controller sessions, with a single active session per Pi;
- account-wide browser/controller session revocation.

The device credential is returned exactly once by `claim_device`. Callers must
deliver it to the Pi over a trusted encrypted enrollment channel and persist it
in a root-readable, owner-only file. Never put it in a public image or browser
bundle.

## What is not implemented yet

This is a storage/authorization core, **not a running public platform**. There
is not yet an HTTP API, account recovery/email verification, CSRF/origin
middleware, WebSocket gateway, outbound Pi agent, command relay, deployment
configuration, or public hostname. Do not expose this module directly to the
internet or describe remote pairing as working.

The next layer must:
1. expose the store through an HTTPS-only API with strict Origin checks,
   secure/HttpOnly/SameSite cookies, login/enrollment rate limits, request-size
   limits, and generic authentication errors;
2. provide a WSS agent channel initiated outbound by each Pi, authenticate the
   device credential before registration, and route only messages addressed to
   the authorized device/session;
3. release all held inputs on controller or agent disconnect and enforce a
   separate Pi-side input watchdog;
4. use a persistent database volume, backups, secret management, TLS, and
   operational monitoring.

## Local tests

From the repository root:

```sh
python3 -m unittest discover -s tests -p 'test_platform_*.py' -v
```

The test suite uses temporary SQLite files and a controllable clock. Production
deployment should use a durable database volume and regular encrypted backups.
