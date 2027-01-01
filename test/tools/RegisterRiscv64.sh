#!/bin/sh
# Tells the Linux kernel to run riscv64 programs with qemu-riscv64, so that a test starts its own programs as on a board (#498).
# For a container that may be changed: it needs the right to mount and to write /proc/sys/fs/binfmt_misc, and a static QEMU, which
# the kernel opens at once (flag F). In a rootless container of Podman the setting stays out of the host.
set -e
qemu=$(command -v qemu-riscv64)
registry=/proc/sys/fs/binfmt_misc
[ -e "$registry/register" ] || mount -t binfmt_misc none "$registry"
if [ ! -e "$registry/qemu-riscv64" ]; then
    # The first 20 bytes of a little-endian 64-bit ELF executable or shared object (e_type 2 or 3) for RISC-V (e_machine 0xf3).
    printf '%s' ':qemu-riscv64:M::\x7fELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\xf3\x00:\xff\xff\xff\xff\xff\xff\xff\x00\xff\xff\xff\xff\xff\xff\xff\xff\xfe\xff\xff\xff:'"$qemu"':F' \
        > "$registry/register"
fi
cat "$registry/qemu-riscv64"
