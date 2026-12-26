#!/usr/bin/env python3
"""Create a Raspberry Pi Imager local manifest for a downloaded OptiCraft image."""
import argparse
import datetime
import hashlib
import json
import lzma
from pathlib import Path

ICON = "https://downloads.raspberrypi.org/raspios_armhf/Raspberry_Pi_OS_(32-bit).png"
PI1_TAGS = ["pi1a", "pi1b", "pi1bplus", "pi1cm1"]


def image_details(image: Path):
    digest = hashlib.sha256()
    size = 0
    with lzma.open(image, "rb") as source:
        while True:
            chunk = source.read(1024 * 1024)
            if not chunk:
                break
            digest.update(chunk)
            size += len(chunk)
    return size, digest.hexdigest()


def create_manifest(image: Path):
    image = image.expanduser().resolve(strict=True)
    if not image.is_file() or image.suffix.lower() != ".xz" or not image.name.endswith(".img.xz"):
        raise ValueError("Expected a compressed Raspberry Pi image ending in .img.xz")
    extract_size, extract_sha256 = image_details(image)
    entry = {
        "name": "OptiCraft Raspberry Pi OS Lite (32-bit)",
        "description": "32-bit Raspberry Pi OS Lite with the OptiCraft controller and optional ARMv6 game build.",
        "icon": ICON,
        "url": image.as_uri(),
        "extract_size": extract_size,
        "extract_sha256": extract_sha256,
        "image_download_size": image.stat().st_size,
        "release_date": datetime.date.today().isoformat(),
        "init_format": "cloudinit-rpi",
        "architecture": "armhf",
        "devices": PI1_TAGS,
        "capabilities": ["user_required"],
    }
    return {
        "imager": {
            "devices": [{
                "name": "Raspberry Pi 1",
                "description": "Original Raspberry Pi models A, B, B+, and Compute Module 1",
                "tags": PI1_TAGS,
                "architecture": "armhf",
            }]
        },
        "os_list": [entry],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="downloaded OptiCraft .img.xz file")
    parser.add_argument("-o", "--output", type=Path,
                        help="manifest output path (defaults beside the image)")
    args = parser.parse_args()
    manifest = create_manifest(args.image)
    output = args.output or args.image.with_name("opticraft-pi-os.rpi-imager-manifest")
    output = output.expanduser().resolve()
    output.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {output}")
    print("Open this manifest in Raspberry Pi Imager 2.x to enable first-boot customisation.")


if __name__ == "__main__":
    main()
