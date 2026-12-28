# OptiCraft website

This directory contains the public-facing OptiCraft landing page and a standalone interactive controller demo at `demo.html`. The GitHub
Actions workflow `.github/workflows/opticraft-website.yml` publishes this
folder to GitHub Pages when it is enabled for the repository and the workflow
is manually run from the Actions tab.

## Current connection behavior

The Connect form accepts a private IPv4 address or a `.local` hostname and
opens that Pi's local controller at port 8080. The Pi login and personal
controller remain served by the Pi itself. The game remains on the Pi's own
display; the website does not stream video.

The Device Hub and separate personal controller page are also included as
static frontend files. The repository now contains the cloud account/device API,
one-time Pi enrollment, outbound WSS agent, and per-device input routing. These
components are **not hosted or deployed yet**. The Device Hub needs to be served
from the same HTTPS origin as the API; a standalone GitHub Pages copy cannot
reach the private API by itself.

Until a cloud host/domain is configured, use the Connect form above for a Pi
on a trusted private LAN. The local controller uses HTTP and is not suitable
for untrusted public Wi-Fi. Do not expose the Pi's port 8080 to the internet.

The website contains no Minecraft game assets.

The publishing workflow uses GitHub Actions, but the repository owner must first enable Pages with the source set to GitHub Actions.

## Enable public publishing

In the repository settings, open **Pages** and set **Build and deployment → Source** to **GitHub Actions**. After enabling it, open **Actions → Publish OptiCraft website → Run workflow**. The deploy workflow is intentionally manual so it does not repeatedly fail while Pages is disabled.


## Standalone controller demo

Open `demo.html` to test the touch layout, movement buttons, action buttons, drag-to-look area, hotbar, keyboard input, event log, and reset behavior. This page is fully self-contained and intentionally simulates inputs in the browser; it does not connect to or send input to a Raspberry Pi. The live Pi controller remains a separate feature.
