#!/bin/bash -e
install -d "${ROOTFS_DIR}/opt/opticraft/control"
install -m 0644 "${STAGE_DIR}/files/control_server.py" "${ROOTFS_DIR}/opt/opticraft/control/control_server.py"
install -m 0644 "${STAGE_DIR}/files/index.html" "${ROOTFS_DIR}/opt/opticraft/control/index.html"
install -m 0644 "${STAGE_DIR}/files/opticraft-web.service" "${ROOTFS_DIR}/etc/systemd/system/opticraft-web.service"
install -m 0644 "${STAGE_DIR}/files/opticraft-game.service" "${ROOTFS_DIR}/etc/systemd/system/opticraft-game.service"
install -d "${ROOTFS_DIR}/etc/modules-load.d"
printf 'uinput\n' > "${ROOTFS_DIR}/etc/modules-load.d/opticraft-uinput.conf"
