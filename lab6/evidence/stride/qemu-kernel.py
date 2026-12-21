#!/usr/bin/env python3
"""Use the same OpenSBI kernel entry as make qemu on QEMU 8.2."""
import os
import sys

args = sys.argv[1:]
loader = ["-device", "loader,file=bin/ucore.img,addr=0x80200000"]
for i in range(len(args) - 1):
    if args[i:i+2] == loader:
        args[i:i+2] = ["-kernel", "bin/ucore.img"]
        break
os.execvp("qemu-system-riscv64", ["qemu-system-riscv64", *args])
