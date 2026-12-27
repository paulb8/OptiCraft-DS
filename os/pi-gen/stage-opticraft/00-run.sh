#!/bin/bash -e
install -d "${ROOTFS_DIR}/var/lib/opticraft"
chmod 0700 "${ROOTFS_DIR}/var/lib/opticraft"
install -d "${ROOTFS_DIR}/opt/opticraft/control"
install -m 0644 "${STAGE_DIR}/files/control_server.py" "${ROOTFS_DIR}/opt/opticraft/control/control_server.py"
install -d "${ROOTFS_DIR}/opt/opticraft/platform"
install -m 0755 "${STAGE_DIR}/files/pi_agent.py" "${ROOTFS_DIR}/opt/opticraft/platform/pi_agent.py"
install -m 0755 "${STAGE_DIR}/files/enroll_pi.py" "${ROOTFS_DIR}/opt/opticraft/platform/enroll_pi.py"
install -m 0644 "${STAGE_DIR}/files/index.html" "${ROOTFS_DIR}/opt/opticraft/control/index.html"
install -m 0644 "${STAGE_DIR}/files/connect.html" "${ROOTFS_DIR}/opt/opticraft/control/connect.html"
install -m 0644 "${STAGE_DIR}/files/settings.html" "${ROOTFS_DIR}/opt/opticraft/control/settings.html"
install -m 0644 "${STAGE_DIR}/files/login.html" "${ROOTFS_DIR}/opt/opticraft/control/login.html"
install -m 0644 "${STAGE_DIR}/files/opticraft-web.service" "${ROOTFS_DIR}/etc/systemd/system/opticraft-web.service"
install -m 0644 "${STAGE_DIR}/files/opticraft-agent.service" "${ROOTFS_DIR}/etc/systemd/system/opticraft-agent.service"
install -m 0644 "${STAGE_DIR}/files/opticraft-game.service" "${ROOTFS_DIR}/etc/systemd/system/opticraft-game.service"
install -d "${ROOTFS_DIR}/etc/modules-load.d"
printf 'uinput\n' > "${ROOTFS_DIR}/etc/modules-load.d/opticraft-uinput.conf"

# pi-gen Trixie enables VC4 KMS/V3D by default; enforce it for SDL KMSDRM.
BOOT_CONFIG="${ROOTFS_DIR}/boot/firmware/config.txt"
if [ ! -f "$BOOT_CONFIG" ]; then
    echo "Missing Raspberry Pi firmware config: $BOOT_CONFIG" >&2
    exit 1
fi
if ! grep -Eq '^dtoverlay=vc4-kms-v3d([,[:space:]]|$)' "$BOOT_CONFIG"; then
    printf '\n# OptiCraft requires the VC4 KMS/V3D driver\ndtoverlay=vc4-kms-v3d\n' >> "$BOOT_CONFIG"
fi

# A binary is optional for a controller-only base image. Never install a game
# binary without the required terrain asset: systemd would silently skip it.
if [ -f "${STAGE_DIR}/files/OptiCraft" ]; then
    if [ ! -s "${STAGE_DIR}/files/assets/terrain.png" ]; then
        echo "Game binary supplied without required assets/terrain.png" >&2
        exit 1
    fi
    install -d "${ROOTFS_DIR}/opt/opticraft/bin"
    install -m 0755 "${STAGE_DIR}/files/OptiCraft" "${ROOTFS_DIR}/opt/opticraft/bin/OptiCraft"
fi
for asset_dir in assets resources; do
    if [ -d "${STAGE_DIR}/files/${asset_dir}" ]; then
        install -d "${ROOTFS_DIR}/opt/opticraft/bin/${asset_dir}"
        cp -a "${STAGE_DIR}/files/${asset_dir}/." "${ROOTFS_DIR}/opt/opticraft/bin/${asset_dir}/"
    fi
done
