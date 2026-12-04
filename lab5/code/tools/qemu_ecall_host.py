"""Native GDB script: observe unmodified QEMU 6.2 TCG and privilege transitions."""
import gdb
import os

TARGET = int(os.environ['LAB5_ECALL_PC'], 16)
MASK = (1 << 64) - 1
pending = []
seen = set()


def value(expr):
    return int(gdb.parse_and_eval(expr)) & MASK


def require(ok, message):
    if not ok:
        raise gdb.GdbError(message)
    print('PASS: ' + message, flush=True)


class Watch(gdb.Breakpoint):
    def __init__(self, name, condition, label):
        super().__init__(name)
        self.predicate = condition
        self.label = label

    def stop(self):
        # Evaluate inside Python: GDB may call a Python stop method before
        # its separately configured native breakpoint condition is applied.
        try:
            if not bool(gdb.parse_and_eval(self.predicate)):
                return False
        except gdb.error:
            return False
        pending.append(self.label)
        self.enabled = False
        return True


Watch('trans_ecall', 'ctx->base.pc_next == 0x%x' % TARGET, 'translate_ecall')
Watch('trans_sret', 'ctx->base.pc_next >= 0xffffffffc0200000ULL', 'translate_sret')


def trace_translation(label):
    original = gdb.selected_frame().name()
    print('TCG guest instruction PC = 0x%x' % value('ctx->base.pc_next'), flush=True)
    gdb.execute('bt 5')
    for _ in range(18):
        if gdb.selected_frame().name() != original:
            break
        print('SOURCE ' + str(gdb.selected_frame().find_sal().line), flush=True)
        gdb.execute('next')
    require(gdb.selected_frame().name() != original, label + ' source next completed')


def trace_interrupt():
    ptr = value('&((RISCVCPU *)cs)->env')
    env = '((CPURISCVState *)0x%x)' % ptr
    old_status = value(env + '->mstatus')
    require(value(env + '->priv') == 0 and value(env + '->pc') == TARGET,
            'actual user ECALL runtime, not a firmware SBI call')
    print('BEFORE: priv=U pc=0x%x a0=%d mstatus=0x%x' %
          (TARGET, value(env + '->gpr[10]'), old_status), flush=True)
    gdb.execute('bt 6')
    gdb.execute('finish')
    print('AFTER: priv=%d pc=0x%x sepc=0x%x scause=%d mstatus=0x%x' %
          tuple(value(env + '->' + name) for name in
                ['priv', 'pc', 'sepc', 'scause', 'mstatus']), flush=True)
    require(value(env + '->priv') == 1, 'exception enters S mode')
    require(value(env + '->sepc') == TARGET and value(env + '->scause') == 8,
            'hardware sepc keeps ECALL address and scause is user ECALL')
    require(value(env + '->pc') == value(env + '->stvec') & ~3,
            'hardware PC redirects to direct stvec')
    require(value(env + '->mstatus') & 0x102 == 0,
            'SPP records U and SIE is cleared on entry')


def trace_return():
    ptr = value('env')
    env = '((CPURISCVState *)0x%x)' % ptr
    before = value(env + '->mstatus')
    print('BEFORE SRET: priv=%d sepc=0x%x mstatus=0x%x' %
          (value(env + '->priv'), value(env + '->sepc'), before), flush=True)
    gdb.execute('bt 6')
    # JIT frames do not provide a normal C unwind chain: finish may skip
    # the return boundary. Step the helper source until set_mode has run.
    for _ in range(40):
        if value(env + '->priv') == 0:
            break
        print('SRET SOURCE ' + str(gdb.selected_frame().find_sal().line), flush=True)
        gdb.execute('next')
    print('AFTER SRET HELPER: priv=%d mstatus=0x%x; next PC=0x%x' %
          (value(env + '->priv'), value(env + '->mstatus'), TARGET + 4), flush=True)
    require(value(env + '->priv') == 0, 'sret helper restores U privilege')
    require(bool(value(env + '->mstatus') & 2) == bool(before & 0x20),
            'SIE is restored from SPIE')
    require(value(env + '->mstatus') & 0x20 != 0,
            'SPIE becomes one after sret')


gdb.execute('set pagination off')
gdb.execute('set confirm off')
gdb.execute('handle SIGPIPE nostop noprint pass')
gdb.execute('run')
while pending:
    label = pending.pop(0)
    print('\n=== ' + label + ' ===', flush=True)
    if label.startswith('translate_'):
        trace_translation(label)
        if label == 'translate_ecall':
            Watch('riscv_cpu_do_interrupt',
                  'cs->exception_index == 8 && ((RISCVCPU *)cs)->env.priv == 0 && '
                  '((RISCVCPU *)cs)->env.pc == 0x%x' % TARGET, 'execute_ecall')
    elif label == 'execute_ecall':
        trace_interrupt()
        Watch('helper_sret', 'env->priv == 1 && env->sepc == 0x%x && '
              '(env->mstatus & 0x100) == 0' % (TARGET + 4), 'execute_sret')
    else:
        trace_return()
    seen.add(label)
    gdb.execute('continue')
require(seen == {'translate_ecall', 'translate_sret', 'execute_ecall', 'execute_sret'},
        'observed both TCG translations and both runtime transitions')
print('QEMU ECALL/SRET SOURCE CHECKS PASSED', flush=True)
