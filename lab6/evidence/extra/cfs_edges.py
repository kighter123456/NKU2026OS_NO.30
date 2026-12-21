"""Exercise CFS callbacks on a private queue, then run a real priority workload."""
import shutil
import subprocess
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[2] / 'code'
CHECK = r'''
    struct run_queue q = {0};
    struct proc_struct a = {0}, b = {0};
    list_init(&a.run_link);
    list_init(&b.run_link);
    struct sched_class *c = &cfs_sched_class;
    c->init(&q);
    assert(!c->pick_next(&q));
    c->proc_tick(&q, &a);
    assert(a.vruntime == 1024 && q.min_vruntime == 1024 && !a.need_resched);
    c->enqueue(&q, &b);
    c->enqueue(&q, &a);
    assert(b.vruntime == 1024 && c->pick_next(&q) == &b && q.proc_num == 2);
    c->dequeue(&q, &b);
    b.lab6_priority = 0xffffffffU;
    c->proc_tick(&q, &b);
    assert(b.vruntime == 1025 && b.need_resched && q.min_vruntime == 1024);
    c->dequeue(&q, &a);
    c->enqueue(&q, &b);
    assert(b.vruntime == 1025 && c->pick_next(&q) == &b);
    c->dequeue(&q, &b);
    b.lab6_priority = 2;
    c->proc_tick(&q, &b);
    assert(b.vruntime == 1537 && q.min_vruntime == 1537 && b.need_resched);
    assert(!c->pick_next(&q) && q.min_vruntime == 1537);
    c->enqueue(&q, &a);
    assert(a.vruntime == 1537 && c->pick_next(&q) == &a);
    c->dequeue(&q, &a);
    assert(!q.proc_num && !a.rq && list_empty(&a.run_link));
    cprintf("CFS placement, ties, accounting and idle floor PASS\n");
'''

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp) / 'code'
    shutil.copytree(SOURCE, root, ignore=shutil.ignore_patterns('obj', 'bin'))
    sched = root / 'kern/schedule/sched.c'
    text = sched.read_text()
    anchor = '    sched_class->init(rq);'
    assert text.count(anchor) == 1
    sched.write_text(text.replace(anchor, anchor + CHECK))
    subprocess.run(['make', '-j4', 'DEFS=-DTEST_CFS'], cwd=root, check=True,
                   stdout=subprocess.DEVNULL)
    run = subprocess.run(['make', 'qemu'], cwd=root, stdin=subprocess.DEVNULL,
                         capture_output=True, timeout=15, check=True)
    output = run.stdout.decode(errors='replace')
    for expected in ('idle floor PASS', 'sched class: CFS_scheduler', 'main: wait pids over',
                     'init check memory pass.'):
        assert expected in output, output[-1000:]
    for line in output.splitlines():
        if line.startswith(('CFS ', 'sched class:', 'main:', 'sched result:', 'init check')):
            print(line)
