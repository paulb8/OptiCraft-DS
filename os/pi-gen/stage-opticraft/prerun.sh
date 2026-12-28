#!/bin/bash -e

# Every pi-gen stage starts with the previous stage rootfs. Without this,
# the custom OptiCraft stage has no rootfs for its install scripts or export.
if [ ! -d "${ROOTFS_DIR}" ]; then
    copy_previous
fi
