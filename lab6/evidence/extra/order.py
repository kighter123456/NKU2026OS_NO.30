"""Run non-preemptive kernel threads in a disposable copy of lab6/code."""
import shutil
import subprocess
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[2] / 'code'
WORKER = r'''
#include <clock.h>
static int work[] = {WORK};
static int worker(void *arg)
{
    int i = (int)(uintptr_t)arg;
    cprintf("start %c %d\n", 'A' + i, (int)ticks);
    for (int j = 0; j < work[i]; j++)
        for (volatile int k = 0; k < 5000000; k++);
    assert(!current->need_resched && current->runs == 1);
    cprintf("done %c %d\n", 'A' + i, (int)ticks);
    return 0;
}
'''
LAUNCH = r'''
    bool saved;
    local_intr_save(saved);
    for (int i = 0; i < sizeof(work) / sizeof(work[0]); i++)
    {
        cprintf("ready %c %d\n", 'A' + i, (int)ticks);
        assert(kernel_thread(worker, (void *)(uintptr_t)i, 0) > 0);
    }
    local_intr_restore(saved);
'''


def run(policy, work, expected, setup='', before_wakeup=''):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / 'code'
        shutil.copytree(SOURCE, root, ignore=shutil.ignore_patterns('obj', 'bin'))
        proc = root / 'kern/process/proc.c'
        code = proc.read_text()
        hook = 'int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)'
        launch = '    int pid = kernel_thread(user_main, NULL, 0);\n    assert(pid > 0);'
        wake = '    set_links(proc);\n'
        for anchor in (hook, launch, wake):
            assert code.count(anchor) == 1
        code = code.replace(hook, WORKER.replace('WORK', work) + setup + hook)
        code = code.replace(wake, wake + before_wakeup)
        proc.write_text(code.replace(launch, LAUNCH))
        subprocess.run(['make', '-j4', 'DEFS=-DTEST_' + policy], cwd=root,
                       check=True, stdout=subprocess.DEVNULL)
        result = subprocess.run(['make', 'qemu'], cwd=root, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=15, check=True)
        log = result.stdout.decode(errors='replace')
        print(policy, work)
        for event, order in [('ready', sorted(expected)), ('start', expected), ('done', expected)]:
            rows = [line.split() for line in log.splitlines() if line.startswith(event + ' ')]
            print(event, *[f'{name}@{tick}' for _, name, tick in rows])
            assert [row[1] for row in rows] == list(order), log[-900:]
        assert f'sched class: {policy}_scheduler' in log and 'init check memory pass.' in log
        print('memory check PASS')


if __name__ == '__main__':
    run('FIFO', '10,1,1', 'ABC')
