"""Guest GDB script: single-step an actual SYS_getpid from U to S and back."""
import gdb
import os

pc = int(os.environ['LAB5_ECALL_PC'], 16)
sret = int(os.environ['LAB5_SRET_PC'], 16)
port = os.environ['LAB5_GDB_PORT']


def value(expr):
    return int(gdb.parse_and_eval(expr)) & ((1 << 64) - 1)


def check(ok, message):
    if not ok:
        raise gdb.GdbError(message)
    print('PASS: ' + message, flush=True)


gdb.execute('set pagination off')
gdb.execute('set confirm off')
gdb.execute('add-symbol-file obj/__user_hello.out')
gdb.execute('target remote 127.0.0.1:' + port)
gdb.execute('thbreak *0x%x' % pc)
gdb.execute('continue')
print('\n=== USER BEFORE ECALL ===', flush=True)
gdb.execute('x/3i $pc')
gdb.execute('info registers pc sp a0 a1 sscratch sstatus satp')
check(value('$pc') == pc and value('$a0') == 18, 'stopped at user SYS_getpid ECALL')
user_sp = value('$sp')
kernel_top = value('$sscratch')
check(user_sp < 0x80000000 and kernel_top >= 0xffffffffc0200000,
      'user sp and separate kernel sscratch identified')
# QEMU 6.2 single-step can cross an entire synchronous trap handler.
# An exact vector breakpoint preserves the hardware entry observation.
gdb.execute('thbreak *__alltraps')
gdb.execute('continue')
print('\n=== HARDWARE TRAP ENTRY ===', flush=True)
gdb.execute('info registers pc sp sepc scause sscratch sstatus')
check(value('$pc') == value('(uintptr_t)__alltraps') and value('$sepc') == pc,
      'ECALL reaches exact trap vector with original sepc')
gdb.execute('thbreak kern/syscall/syscall.c:syscall')
gdb.execute('continue')
print('\n=== KERNEL DISPATCH ===', flush=True)
gdb.execute('p current->pid')
gdb.execute('p/x current->tf->epc')
gdb.execute('p current->tf->gpr.a0')
gdb.execute('info registers sp sscratch')
check(value('current->tf->epc') == pc + 4, 'handler advances saved epc exactly four bytes')
check(value('current->tf->gpr.sp') == user_sp and value('$sscratch') == 0,
      'SAVE_ALL preserves user sp and clears sscratch in kernel')
gdb.execute('thbreak *0x%x' % sret)
gdb.execute('continue')
print('\n=== BEFORE SRET ===', flush=True)
gdb.execute('x/2i $pc')
gdb.execute('info registers pc sp sepc a0 sscratch sstatus')
check(value('$sepc') == pc + 4 and value('$a0') == 2,
      'SYS_getpid result and next user instruction are restored')
check(value('$sp') == user_sp and value('$sscratch') == kernel_top,
      'RESTORE_ALL reinstates user sp and next kernel stack')
check(value('$sstatus') & 0x100 == 0, 'SPP selects U mode')
# Match an exact resume PC: old QEMU may miss the step-stop after SRET.
gdb.execute('thbreak *0x%x' % (pc + 4))
gdb.execute('continue')
print('\n=== USER AFTER SRET ===', flush=True)
gdb.execute('x/3i $pc')
gdb.execute('info registers pc sp a0 sstatus sscratch')
check(value('$pc') == pc + 4 and value('$a0') == 2 and value('$sp') == user_sp,
      'SRET resumes exact user PC, result and stack')
print('GUEST ECALL/SRET CHECKS PASSED', flush=True)
gdb.execute('detach')
