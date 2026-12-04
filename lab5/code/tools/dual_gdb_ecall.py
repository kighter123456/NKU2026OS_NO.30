#!/usr/bin/env python3
"""Reuse Lab2's QEMU 6.2 debug build for a native + guest GDB ECALL trace."""
import argparse
import os
from pathlib import Path
import re
import signal
import socket
import subprocess
import time

ROOT = Path(__file__).resolve().parent.parent
EVIDENCE = ROOT.parent / 'report' / 'evidence' / 'dual-gdb'


def instruction(program, function, opcode):
    text = subprocess.check_output(['riscv64-unknown-elf-objdump', '-d', str(program)], text=True)
    if function:
        text = re.search(r'<%s>:(.*?)(?=\n[0-9a-f]+ <|\Z)' % function,
                         text, re.S).group(1)
    match = re.search(r'^\s*([0-9a-f]+):[^\n]*\b%s\b' % opcode, text, re.M)
    if not match:
        raise RuntimeError('Instruction not found: ' + opcode)
    return int(match.group(1), 16)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', required=True)
    args = parser.parse_args()
    os.chdir(ROOT)
    EVIDENCE.mkdir(parents=True, exist_ok=True)
    target = instruction('obj/__user_hello.out', 'sys_getpid', 'ecall')
    ret = instruction('bin/kernel', '__trapret', 'sret')
    with socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        port = listener.getsockname()[1]
    env = dict(os.environ, LAB5_ECALL_PC=hex(target), LAB5_SRET_PC=hex(ret),
               LAB5_GDB_PORT=str(port))
    command = ['gdb', '-q', '-nx', '-batch', '-ex', 'set pagination off',
               '-ex', 'set startup-with-shell off', '-ex', 'set auto-load off',
               '-ex', 'set confirm off', '-ex', 'source tools/qemu_ecall_host.py',
               '--args', args.qemu, '-machine', 'virt', '-m', '128M',
               '-icount', 'shift=0,sleep=off',
               '-display', 'none', '-monitor', 'none', '-serial',
               'file:' + str(EVIDENCE / 'qemu.log'), '-bios', 'default',
               '-kernel', 'bin/ucore.img', '-gdb', 'tcp:127.0.0.1:' + str(port), '-S']
    guest = None
    with (EVIDENCE / 'host-gdb.log').open('w') as hlog, \
            (EVIDENCE / 'guest-gdb.log').open('w') as glog:
        hlog.write('$ ' + ' '.join(command) + '\n'); hlog.flush()
        host = subprocess.Popen(command, env=env, stdout=hlog,
                                stderr=subprocess.STDOUT, start_new_session=True)
        try:
            deadline = time.monotonic() + 240
            while True:
                if host.poll() is not None:
                    raise RuntimeError('Host GDB exited before guest attachment')
                try:
                    with socket.create_connection(('127.0.0.1', port), timeout=.2):
                        break
                except OSError:
                    if time.monotonic() > deadline:
                        raise RuntimeError('QEMU stub did not start')
                    time.sleep(.1)
            guest = subprocess.Popen(['gdb-multiarch', '-q', '-nx', '-batch', 'bin/kernel',
                                      '-ex', 'source tools/guest_ecall.py'],
                                     env=env, stdout=glog, stderr=subprocess.STDOUT)
            if guest.wait(timeout=600):
                raise RuntimeError('Guest GDB trace failed')
            if host.wait(timeout=180):
                raise RuntimeError('Host GDB trace failed')
        finally:
            if guest and guest.poll() is None:
                guest.kill(); guest.wait()
            try:
                os.killpg(host.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            if host.poll() is None:
                host.wait(timeout=10)
    assert 'GUEST ECALL/SRET CHECKS PASSED' in (EVIDENCE / 'guest-gdb.log').read_text()
    assert 'QEMU ECALL/SRET SOURCE CHECKS PASSED' in (EVIDENCE / 'host-gdb.log').read_text()
    assert 'init check memory pass.' in (EVIDENCE / 'qemu.log').read_text()
    print('PASS: actual TCG translation, user ECALL, supervisor dispatch and SRET to user')


if __name__ == '__main__':
    main()
