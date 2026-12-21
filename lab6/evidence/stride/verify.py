"""Run the supplied scheduler tests and extra Stride checks in a disposable tree."""
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[2] / 'code'
CHECK = r"""
static void check_order(uint32_t a, uint32_t b, int expected)
{
    struct proc_struct x = {.lab6_stride = a}, y = {.lab6_stride = b};
    assert(proc_stride_comp_f(&x.lab6_run_pool, &y.lab6_run_pool) == expected);
    assert(proc_stride_comp_f(&y.lab6_run_pool, &x.lab6_run_pool) == -expected);
}

void check_stride_edges(void)
{
    check_order(20, 20, 0);
    check_order(0, 100, -1);
    check_order(0xfffffff0U, 0x10U, -1);
    cprintf("Stride comparator: equal, ordinary and wraparound PASS\n");

    struct run_queue q = {0};
    stride_init(&q);
    assert(q.max_time_slice == MAX_TIME_SLICE && list_empty(&q.run_list));
    assert(stride_pick_next(&q) == NULL);
    struct proc_struct p[5] = {0};
    uint32_t weights[] = {0, 1, 2, 0xffffffffU};
    uint32_t steps[] = {BIG_STRIDE, BIG_STRIDE, BIG_STRIDE / 2, 1};
    for (int i = 0; i < 4; ++i) {
        p[i].lab6_priority = weights[i];
        p[i].lab6_stride = 0xfffffff0U;
        p[i].time_slice = q.max_time_slice + 1;
        stride_enqueue(&q, &p[i]);
        assert(p[i].time_slice == q.max_time_slice);
        assert(stride_pick_next(&q) == &p[i] && q.proc_num == 1);
        assert(p[i].lab6_stride == 0xfffffff0U + steps[i]);
        stride_dequeue(&q, &p[i]);
        assert(!p[i].rq && !q.lab6_run_pool && !q.proc_num);
        p[i].time_slice = 1;
        stride_enqueue(&q, &p[i]);
        assert(p[i].lab6_stride == 0xfffffff0U + steps[i] && p[i].time_slice == 1);
        stride_dequeue(&q, &p[i]);
        stride_proc_tick(&q, &p[i]);
        stride_proc_tick(&q, &p[i]);
        assert(p[i].time_slice == 0 && p[i].need_resched);
        p[i].time_slice = 2;
        stride_proc_tick(&q, &p[i]);
        assert(p[i].time_slice == 1 && p[i].need_resched);
    }
    cprintf("Stride step, requeue, tick and empty heap PASS\n");

    // Remove an interior node, then test root replacement across a wrap.
    p[0].lab6_stride = 0xfffffff0U;
    p[1].lab6_stride = 0x10U;
    p[2].lab6_stride = 0x40U;
    for (int i = 0; i < 3; ++i) stride_enqueue(&q, &p[i]);
    assert(q.lab6_run_pool == &p[0].lab6_run_pool);
    stride_dequeue(&q, &p[2]);
    assert(!p[2].lab6_run_pool.left && !p[2].lab6_run_pool.right &&
           !p[2].lab6_run_pool.parent && !p[2].rq && q.proc_num == 2);
    assert(stride_pick_next(&q) == &p[0]);
    stride_dequeue(&q, &p[0]);
    assert(q.lab6_run_pool == &p[1].lab6_run_pool && !q.lab6_run_pool->parent);
    stride_dequeue(&q, &p[1]);
    assert(!q.proc_num && !stride_pick_next(&q));
    cprintf("Stride non-root removal and root replacement PASS\n");

    int counts[5] = {0};
    for (int i = 0; i < 5; ++i) {
        p[i].lab6_priority = i + 1;
        p[i].lab6_stride = 0;
        stride_enqueue(&q, &p[i]);
    }
    for (int k = 0; k < 15000; ++k) {
        struct proc_struct *next = stride_pick_next(&q);
        assert(next && q.proc_num == 5 && next->rq == &q);
        ++counts[next - p];
        stride_dequeue(&q, next);
        stride_enqueue(&q, next);
    }
    for (int i = 0; i < 5; ++i) {
        int delta = counts[i] - 1000 * (i+1);
        assert(delta >= -2 && delta <= 2);
    }
    cprintf("Stride 15000 picks: %d %d %d %d %d PASS\n",
            counts[0], counts[1], counts[2], counts[3], counts[4]);
}
"""


def verify(log, edges):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp) / 'code'
        shutil.copytree(SOURCE, work, ignore=shutil.ignore_patterns('obj', 'bin', '.git'))
        subprocess.run([sys.executable, 'tools/inject.py', str(work)], cwd=SOURCE, check=True)
        if edges:
            with (work / 'kern/schedule/default_sched_stride.c').open('a') as file:
                file.write(CHECK)
            sched = work / 'kern/schedule/sched.c'
            anchor = 'test_lab6_stride_scheduler();'
            code = sched.read_text()
            assert code.count(anchor) == 1
            sched.write_text(code.replace(anchor, anchor + '\n    extern void check_stride_edges(void);\n    check_stride_edges();'))
        subprocess.run(['make', 'build-priority'], cwd=work, check=True, stdout=subprocess.DEVNULL)
        run = subprocess.run(['timeout', '18', 'make', 'qemu'], cwd=work, stdin=subprocess.DEVNULL, capture_output=True)
        log.write_bytes(run.stdout)
        run.check_returncode()
        for expected in [b'[Test RR Scheduler] PASS', b'[Test Stride Scheduler] PASS',
                         b'main: wait pids over', b'init check memory pass.']:
            assert expected in run.stdout, expected
        assert b'panic' not in run.stdout
        if edges:
            assert b'Stride 15000 picks:' in run.stdout


if __name__ == '__main__':
    verify(Path(sys.argv[1]), '--edges' in sys.argv[2:])
