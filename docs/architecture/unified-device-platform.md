# OptiCraft unified device platform

## Goal

Keep one OptiCraft codebase and one public website while allowing a user to register multiple Raspberry Pis. The game renders locally on each Pi's attached monitor or TV. A phone or computer is only an input controller; gameplay video is never relayed by the controller service.

This document is the implementation contract for the future hosted device platform. It does not claim that the hosted service or remote pairing is deployed.

## Components

1. **Public OptiCraft web app** — user sign-in, device list, device naming, pairing, session selection, and the controller UI.
2. **Central platform API** — account authentication, device ownership, one-time enrollment codes, session authorization, device presence, and revocation.
3. **Pi agent** — runs beside the game, keeps an outbound authenticated TLS connection to the platform, and reports its stable device ID and presence.
4. **Local game/controller service** — owns input injection and the Pi's local settings. It must never accept a command merely because the caller knows a device ID or local IP address.

## Device identity and enrollment

- Generate a random UUID once per Pi and persist it in the Pi's protected state directory. Re-imaging must not silently clone a shared identity.
- A newly installed Pi starts unclaimed. The user requests a short-lived, single-use enrollment code from the signed-in website and enters it on that Pi (or scans a QR code containing the same code).
- Enrollment binds that device ID to exactly one account. A device already owned by another account must require an explicit owner-side release/reset flow.
- Exchange the enrollment code for a unique per-device credential. Store it with owner-only file permissions; never put it in the public website, source code, logs, or a shared image.
- Device display name is account/device metadata with a bounded length. It is not an authentication factor.

## Authenticated connection and sessions

- The Pi initiates an outbound TLS connection (WSS) to the central service. Do not require router port forwarding or expose the Pi's local port 8080.
- Authenticate each connection with that Pi's credential. The server checks that the credential, device ID, owner account, and active connection all agree.
- A browser session is authorized for a specific account and a specific device. Every input message is checked against that exact device/session binding.
- A user may have multiple registered Pis, but a controller session must select one device explicitly. No broadcast input across all devices.
- Permit one controlling browser session per Pi by default. A deliberate handoff revokes the previous controller before the new one becomes active.
- Use short-lived browser sessions, secure/HttpOnly/SameSite cookies, CSRF protection, origin checks, rate limits, and server-side authorization on every state-changing request. Hosted traffic must use HTTPS/WSS only.
- On browser close, session expiry, network loss, device disconnect, or revocation, send release-all where possible and independently expire held inputs on the Pi. The Pi-side timeout is mandatory because a network release message can be lost.
- Device removal revokes its credential and all browser sessions immediately. Password changes and account recovery must support session/device revocation.

## Suggested API contract

These are proposed routes and message shapes, not deployed endpoints.

| Route | Purpose |
| --- | --- |
| POST /v1/enrollments | Signed-in user creates a short-lived one-time code for a new Pi |
| POST /v1/devices/claim | Pi exchanges enrollment code for its unique device credential |
| GET /v1/devices | User lists only devices owned by their account |
| PATCH /v1/devices/{deviceId} | Rename an owned device |
| DELETE /v1/devices/{deviceId} | Revoke and remove an owned device |
| POST /v1/devices/{deviceId}/sessions | Create an authorized controller session for one device |
| DELETE /v1/sessions/{sessionId} | End a controller session and release inputs |

After connecting, the Pi sends a heartbeat containing its device ID, agent version, and game-running status. Do not include passwords, enrollment codes, or device credentials in heartbeats.

Controller input messages include a server-issued session ID, sequence number, and a bounded action payload. The server routes only to the Pi bound to that session. The Pi rejects stale sequence numbers, unknown actions, oversized payloads, and commands for another device.

## Privacy and operational requirements

- Do not relay screen frames, audio, game state, world files, or chat through the controller platform. Only presence and the minimum control messages are needed.
- Do not log passwords, cookies, enrollment codes, device credentials, or raw control payloads. Keep audit events limited to account/device/session IDs, event type, and timestamp.
- Apply per-account and per-device rate limits, enrollment-code attempt limits, connection quotas, and message-size limits.
- Use a database with unique constraints for device IDs and credential hashes. Store only a hash of long-lived device credentials where practical.
- Provide device rename, disconnect, revoke, account recovery, and credential rotation flows.
- Test cross-account isolation, two-Pi routing, simultaneous controllers, reconnects, expired enrollment, replayed messages, lost release messages, and revocation while connected.

## Current implementation boundary

The repository has a local LAN controller, local device discovery, per-Pi name/password settings, browser sessions, password-change session revocation, cross-origin POST rejection, a single-controller lease, and a loopback-only credential-protected bridge for the cloud agent. The `platform/` directory now contains a tested SQLite identity/session store, an HTTPS-edge FastAPI account/device API, a WSS gateway, a one-time Pi enrollment utility, and an outbound Pi agent that relays input without streaming gameplay. The Pi image build installs the agent and enrollment utility. This is not deployed: the public website still accepts a local Pi address, and hosting/domain configuration, account recovery, multi-instance connection coordination, live TLS integration tests, and physical Pi 1 testing remain outstanding.

The LAN controller uses HTTP and is not safe to expose to the public internet. Do not port-forward its port 8080 or use its login over untrusted public Wi-Fi.
