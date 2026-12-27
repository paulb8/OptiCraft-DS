# OptiCraft website

This directory contains the public-facing OptiCraft landing page. The GitHub
Actions workflow `.github/workflows/opticraft-website.yml` publishes this
folder to GitHub Pages when it is enabled for the repository and this branch
receives a website change.

## Current connection behavior

The Connect form accepts a private IPv4 address or a `.local` hostname and
opens that Pi's local controller at port 8080. The Pi login and personal
controller remain served by the Pi itself. The game remains on the Pi's own
display; the website does not stream video.

This is deliberately a local-network connection page, not a pretend cloud
account system. Automatic cross-network discovery, central user accounts,
device registration, secure remote sessions, and hosted per-device pages
still require a real backend and HTTPS service. Do not expose the Pi's port
8080 to the internet; the current local controller uses HTTP and is intended
only for a trusted private network.

The website contains no Minecraft game assets.

The publishing workflow is configured to enable GitHub Pages automatically when repository permissions allow it.

## Enable public publishing

In the repository settings, open **Pages** and set **Build and deployment → Source** to **GitHub Actions**. The workflow in `.github/workflows/opticraft-website.yml` will then publish this folder on the next website change (or when manually run from Actions).
