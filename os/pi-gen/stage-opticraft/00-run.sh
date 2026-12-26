#!/bin/bash -e
install -d "${ROOTFS_DIR}/opt/opticraft/control"
install -m 0644 "${STAGE_DIR}/files/control_server.py" "${ROOTFS_DIR}/opt/opticraft/control/control_server.py"
install -m 0644 "${STAGE_DIR}/files/index.html" "${ROOTFS_DIR}/opt/opticraft/control/index.html"
install -m 0644 "${STAGE_DIR}/files/opticraft-web.service" "${ROOTFS_DIR}/etc/systemd/system/opticraft-web.service"
install -m 0644 "${STAGE_DIR}/files/opticraft-game.service" "${ROOTFS_DIR}/etc/systemd/system/opticraft-game.service"
install -d "${ROOTFS_DIR}/etc/modules-load.d"
printf 'uinput\n' > "${ROOTFS_DIR}/etc/modules-load.d/opticraft-uinput.conf"

# A binary is optional for a controller-only base image. If supplied, install
# it with user-provided assets so the game service can start it at boot.
if [ -f "${STAGE_DIR}/files/OptiCraft" ]; then
    install -d "${ROOTFS_DIR}/opt/opticraft/bin"
    install -m 0755 "${STAGE_DIR}/files/OptiCraft" "${ROOTFS_DIR}/opt/opticraft/bin/OptiCraft"
fi
for asset_dir in assets resources; do
    if [ -d "${STAGE_DIR}/files/${asset_dir}" ]; then
        install -d "${ROOTFS_DIR}/opt/opticraft/bin/${asset_dir}"
        cp -a "${STAGE_DIR}/files/${asset_dir}/." "${ROOTFS_DIR}/opt/opticraft/bin/${asset_dir}/"
    fi
done
