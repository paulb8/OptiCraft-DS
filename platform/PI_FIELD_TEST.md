# Raspberry Pi field-test checklist

Use this checklist when testing OptiCraft on the physical Raspberry Pi. Record the Pi model, OS release, game build/commit, display resolution, and whether the test is local or cloud-connected. Do not publish passwords, enrollment codes, device credentials, cookies, or logs containing them.

## 1. Hardware and local game

Before copying the package to the Pi:

- [ ] Download the full `opticraft-pi1-armv6` artifact and extract the entire folder; do not copy only `bin/OptiCraft`.
- [ ] Read `RUNTIME-STATUS.txt` and `README-FIRST.txt`. Do not expect the game service to launch when the status is `INCOMPLETE_MISSING_ASSETS`.
- [ ] Confirm `bin/assets/terrain.png` exists and is non-empty. Game assets are not redistributed by CI; supply them from an authorized OptiCraft installation.
- [ ] Verify package files with `sha256sum -c SHA256SUMS` from the extracted package directory.

- [ ] Confirm the Pi boots reliably and the game starts on its attached display.
- [ ] Confirm the display resolution and refresh rate are what the test intends to use.
- [ ] Connect the phone and Pi to the same trusted private Wi-Fi network.
- [ ] Open the local controller page at `http://opticraft.local:8080` (or the Pi's trusted-LAN address).
- [ ] Pair/use the controller and verify each supported key, mouse button, and look gesture.
- [ ] Verify that physical keyboard/mouse input still takes priority where configured.
- [ ] Close or background the controller page while an input is held; verify the Pi watchdog/release-all behavior clears it.
- [ ] Reconnect and verify controls work again without restarting the game.
- [ ] Observe gameplay for at least 30 minutes; note crashes, freezes, heat warnings, or input lag.
- [ ] Stop the game normally and confirm systemd removes the stale PID file; start it again and confirm the display returns.
- [ ] If the game exits unexpectedly, confirm systemd restarts it and the controller reports the correct game-running state.
- [ ] Reboot the Pi three times and confirm the controller service starts each time; confirm the game starts only when its executable and terrain asset are present.
- [ ] After a controller disconnect while a key is held, confirm release-all or the local three-second watchdog clears the key.
- [ ] Check memory and temperature near the beginning and end of the 30-minute run; record measurements rather than estimating.

## 2. Basic performance notes

Record observations rather than guessing FPS:

| Measurement | Result |
| --- | --- |
| Raspberry Pi model / RAM | |
| OS and kernel | |
| Game build / commit | |
| Display resolution | |
| Approximate FPS (and how measured) | |
| Time until first playable frame | |
| Input responsiveness (subjective or measured) | |
| Temperature / throttling warning | |
| Crash or rendering issue | |

Use the same scene, resolution, and measurement method when comparing later builds. A 3DS is the visual target, not a claim that Pi 1 hardware can match its performance.

## 3. Cloud connection (only after a real HTTPS platform URL exists)

- [ ] Confirm the dashboard opens over HTTPS and its `/healthz` endpoint reports healthy.
- [ ] Sign in and create a one-time enrollment code for this specific Pi.
- [ ] Enroll the Pi using the documented `platform/enroll_pi.py` process.
- [ ] Confirm the device appears online under the chosen device name.
- [ ] Open that device's controller page and verify input reaches only that Pi.
- [ ] If a second Pi is available, connect both and verify each controller affects only its selected Pi.
- [ ] Disconnect the phone/browser and verify held inputs are released.
- [ ] Stop the Pi agent briefly and verify the dashboard marks the Pi offline; restart it and verify it reconnects.
- [ ] Revoke the device credential and verify the old credential can no longer reconnect.
- [ ] Restart the platform service and verify SQLite data and device registrations persist.
- [ ] Verify a browser session expires and logout invalidates it; verify a controller session expires or is revoked.
- [ ] Verify logs and error reports contain no passwords, enrollment codes, browser cookies, controller tokens, or device credentials.

Cloud checks cannot be completed until the hosting service is actually deployed and a real HTTPS hostname is available. A successful CI run is not a live-server or physical-Pi test.

## Network and credential safety

- Keep local port 8080 on the trusted LAN only. Never port-forward it or expose it directly to the internet.
- Do not use the local HTTP controller over public or untrusted Wi-Fi.
- Cloud enrollment must use the real HTTPS platform origin; the agent connection must use WSS.
- Keep `/var/lib/opticraft/device-credential` private (mode 0600). Never paste its contents into chat, issues, screenshots, or logs.
- Do not test with a real password or credential in a public issue. Redact device IDs if sharing logs publicly.
- The cloud platform is a private test deployment until recovery, operational monitoring, backups, and real-device testing are complete.

## Report format

When a test fails, capture: test section and checkbox, exact error text (with secrets removed), Pi model, OS, game commit, and the last step that worked. Include whether the Pi display/game itself continued working. This helps distinguish game/rendering problems from controller, Wi-Fi, or cloud-gateway problems.


## 4. Clean install, update, and recovery

- [ ] Test on a spare SD card or a backed-up card first; do not overwrite the only working installation.
- [ ] Record the current source commit, OS image version, and SHA256 checksums before updating.
- [ ] Keep an offline copy of the previous known-good image and the complete runtime package.
- [ ] Install a fresh image, boot it, and verify the services before enrolling the Pi in the cloud.
- [ ] Apply an update, reboot, and verify game startup, controller startup, and input release behavior.
- [ ] Simulate a failed update only on a spare card; confirm the previous image can be restored.
- [ ] Restore platform data from a backup into a test instance and verify account/device records are present.
- [ ] Keep backups encrypted and access limited; never include raw device credentials or browser session tokens in a shared test report.

For a self-hosted platform backup, stop writes briefly or use SQLite's online backup API rather than copying only the live database file while WAL writes may be active. Example on the host:

\`\`\`sh
sqlite3 /var/lib/opticraft-platform/platform.sqlite3 \\
  ".backup '/secure-backup/opticraft-platform.sqlite3'"
chmod 600 /secure-backup/opticraft-platform.sqlite3
\`\`\`

For a Railway deployment, configure a persistent volume for /data before relying on the service. A container filesystem alone is not a backup. Test restoring the backup into a separate staging instance before treating it as recoverable.

## 5. Release gate

A release is not hardware-ready until the physical checklist is completed on the target Pi 1 with the intended display and authorized game assets. A successful cross-compile or QEMU smoke test proves neither graphics initialization nor playable frame rate. A cloud release additionally requires a real HTTPS/WSS deployment, persistent storage, tested restore, and two-device isolation checks. Keep the project marked **test build** until those gates are recorded.
