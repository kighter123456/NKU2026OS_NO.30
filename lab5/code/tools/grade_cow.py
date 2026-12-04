#!/usr/bin/env python3
"""Run independent COW tests without changing the supplied grading suite."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
EVIDENCE = ROOT.parent / 'report' / 'evidence' / 'cow'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default=os.environ.get('QEMU', 'qemu-system-riscv64'))
    args = parser.parse_args()
    EVIDENCE.mkdir(parents=True, exist_ok=True)
    build = ['make', '-j4', 'DEFS=-DLAB5_COW_TEST -DTEST=cowtest '
             '-DTESTSTART=_binary_obj___user_cowtest_out_start '
             '-DTESTSIZE=_binary_obj___user_cowtest_out_size']
    subprocess.run(['make', 'clean'], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    with (EVIDENCE / 'build.log').open('wb') as log:
        subprocess.run(build, cwd=ROOT, check=True, stdout=log, stderr=subprocess.STDOUT)
    command = [args.qemu, '-machine', 'virt', '-m', '128M', '-nographic',
               '-bios', 'default', '-kernel', 'bin/ucore.img', '-no-reboot']
    result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=90)
    (EVIDENCE / 'qemu.log').write_bytes(result.stdout)
    text = result.stdout.decode('utf-8', errors='replace').replace('\r', '')
    checks = {
        'qemu_exited_normally': result.returncode == 0,
        'kernel_state_and_oom_checks': 'COW KERNEL SELFTESTS PASSED' in text,
        'real_user_write_faults': 'COW USER TESTS PASSED' in text,
        'nested_fork_isolation': 'COW user nested writes isolated.' in text,
        'kernel_wait_copyout': 'COW wait copyout passed.' in text,
        'parent_first_write': 'COW parent-first write isolated.' in text,
        'cross_page_kernel_write': 'COW cross-page kernel copyout passed.' in text,
        'genuine_readonly_protection': 'COW genuine read-only write rejected.' in text,
        'all_resources_reclaimed': 'init check memory pass.' in text,
        'no_kernel_panic': 'kernel panic' not in text,
    }
    (EVIDENCE / 'summary.json').write_text(json.dumps(checks, indent=2) + '\n', encoding='utf-8')
    print(text[text.find('check_alloc_page'):])
    for name, passed in checks.items():
        print(('PASS' if passed else 'FAIL') + ': ' + name)
    if not all(checks.values()):
        raise SystemExit(1)


if __name__ == '__main__':
    main()
