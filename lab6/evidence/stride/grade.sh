#!/bin/sh
# Run from either scheduling configuration. Only the QEMU boot argument changes.
set -eu
here=$(CDPATH= cd "$(dirname "$0")" && pwd)
cd "$here/../../code"
work=$(mktemp -d)
trap 'rmdir "$work" 2>/dev/null || true' EXIT
timeout 45s make grade GDB=gdb-multiarch QEMU="$here/qemu-kernel.py" GRADE_TMP="$work/grade"
