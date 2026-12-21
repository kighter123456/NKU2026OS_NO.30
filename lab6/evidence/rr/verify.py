"""Reproduce RR checks in disposable copies. Run from the P2.2 revision."""
import argparse
import csv
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[2] / "code"
SCHED = "kern/schedule/sched.c"
PROC = "kern/process/proc.c"
RR = "kern/schedule/default_sched.c"
PROBE = r'''
#include "../../tools/test_lab6.c"

void check_rr_queue(void)
{
    test_lab6_rr_scheduler();
    struct run_queue q = {.max_time_slice = 7};
    struct proc_struct a = {0}, b = {0};
    list_init(&a.run_link);
    list_init(&b.run_link);
    RR_init(&q);
    assert(!RR_pick_next(&q) && q.max_time_slice == 7 && q.proc_num == 0);
    RR_enqueue(&q, &a);
#ifdef RR_DUPLICATE
    RR_enqueue(&q, &a);
    panic("duplicate enqueue was accepted");
#endif
    b.time_slice = 8;
    RR_enqueue(&q, &b);
    assert(b.time_slice == 7 && a.time_slice == 7);
    assert(RR_pick_next(&q) == &a && q.proc_num == 2);
    RR_dequeue(&q, &a);
    assert(q.proc_num == 1 && !a.rq && list_empty(&a.run_link));
    a.time_slice = 1;
    RR_enqueue(&q, &a);
    assert(a.time_slice == 1 && a.rq == &q && RR_pick_next(&q) == &b);
    RR_dequeue(&q, &b);
    assert(RR_pick_next(&q) == &a && q.proc_num == 1);
    RR_dequeue(&q, &a);
    assert(!RR_pick_next(&q) && !q.proc_num);
    RR_proc_tick(&q, &a);
    assert(a.time_slice == 0 && a.need_resched);
    RR_proc_tick(&q, &a);
    assert(a.time_slice == 0);
    RR_enqueue(&q, &a);
    assert(a.time_slice == 7);
    RR_dequeue(&q, &a);
    RR_proc_tick(&q, &a);
    assert(a.time_slice == 6 && a.need_resched);
    cprintf("RR queue and tick checks passed\n");
}
'''


def edit(root, name, old, new):
    path = root / name
    src = path.read_text()
    assert src.count(old) == 1, (name, old)
    path.write_text(src.replace(old, new))


def trace(root):
    # Exercise the idle-only path before the first kernel thread is created.
    edit(root, PROC, "    current = idleproc;", """    current = idleproc;
    extern void check_rr_queue(void);
    check_rr_queue();
    schedule();
    assert(current == idleproc && current->rq == NULL);
    idleproc->need_resched = 1;""")
    edit(root, SCHED, "    current->need_resched = 0;", """    unsigned before = rq->proc_num;
    int request = current->need_resched, slice = current->time_slice;
    current->need_resched = 0;""")
    edit(root, SCHED, "    struct proc_struct *next = sched_class_pick_next();",
         """    unsigned queued = rq->proc_num;
    struct proc_struct *next = sched_class_pick_next();""")
    edit(root, SCHED, "    next->runs++;", r'''    next->runs++;
    cprintf("RR from=%d state=%d to=%d q=%u/%u/%u slice=%d/%d request=%d/%d\n",
            current->pid, current->state, next->pid, before, queued, rq->proc_num,
            slice, next->time_slice, request, (int)current->need_resched);''')
    edit(root, SCHED, "                sched_class_enqueue(proc);", r'''                sched_class_enqueue(proc);
                cprintf("wake pid=%d q=%u\n", proc->pid, rq->proc_num);''')


def counter(root, quantum):
    edit(root, "kern/schedule/sched.h", "#define MAX_TIME_SLICE 5",
         f"#define MAX_TIME_SLICE {quantum}")
    edit(root, SCHED, "void schedule(void)", "unsigned rr_switches;\nvoid schedule(void)")
    edit(root, SCHED, "        proc_run(next);", "        ++rr_switches;\n        proc_run(next);")
    edit(root, PROC, "    int pid = kernel_thread(user_main, NULL, 0);",
         """    extern unsigned rr_switches;
    rr_switches = 0;
    int pid = kernel_thread(user_main, NULL, 0);""")
    edit(root, PROC, "    sbi_shutdown();",
         r'''    cprintf("RR switches=%u\n", rr_switches);
    sbi_shutdown();''')


def run(out, name, target, quantum=None):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        shutil.copytree(SOURCE, root, dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns("bin", "obj", ".git"))
        duplicate = name == "duplicate"
        if target == "rrpair":
            (root / "user/rrpair.c").write_text("""
#include <ulib.h>
int main(void) {
    int pid = fork();
    assert(pid >= 0);
    if (pid == 0) exit(23);
    yield();
    int status = 0;
    assert(waitpid(pid, &status) == 0 && status == 23);
    return 0;
}
""")
        if quantum is not None:
            counter(root, quantum)
        elif name.startswith("trace") or duplicate:
            trace(root)
            with (root / RR).open("a") as file:
                if duplicate:
                    file.write("\n#define RR_DUPLICATE\n")
                file.write(PROBE)
        for goal in ["clean", "build-" + target]:
            build = subprocess.run(["make", goal], cwd=root, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True, timeout=60)
            if build.returncode:
                raise RuntimeError(build.stdout)
        result = subprocess.run(["timeout", "20", "make", "qemu"], cwd=root,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        log = result.stdout
        (out / (name + ".log")).write_text(log)
        result.check_returncode()
        assert "sched class: RR_scheduler" in log
        if duplicate:
            assert "kernel panic at kern/schedule/default_sched.c" in log
            assert "assertion failed: proc->rq == NULL" in log
            return
        assert "panic" not in log and "init check memory pass." in log
        assert "all user-mode processes have quit." in log
        if name.startswith("trace"):
            assert "[Test RR Scheduler] PASS" in log and "RR queue and tick checks passed" in log
        if target == "rrpair":
            assert "wake pid=3 q=1" in log
            assert "RR from=2 state=2 to=3 q=1/2/1" in log
        elif target == "yield":
            assert re.findall(r"iteration (\d+)\.", log) == list("01234")
            assert "yield pass." in log
        else:
            acc = [int(x) for x in re.findall(r"main: pid \d+, acc (\d+), time \d+", log)]
            assert len(acc) == 5 and min(acc) > 0 and "sched result:" in log
            if quantum is not None:
                switches = int(re.search(r"RR switches=(\d+)", log)[1])
                return [quantum, switches, *acc, sum(acc), max(acc) - min(acc)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=Path, help="new directory for logs and CSV")
    parser.add_argument("--rounds", type=int, default=3)
    args = parser.parse_args()
    out = args.output
    out.mkdir(parents=True, exist_ok=False)
    for target in ("priority", "yield"):
        run(out, target, target)
        run(out, "trace-" + target, target)
    run(out, "trace-pair", "rrpair")
    run(out, "duplicate", "yield")
    with (out / "slices.csv").open("w", newline="") as file:
        table = csv.writer(file, lineterminator="\n")
        table.writerow(["round", "ticks", "switches", "acc1", "acc2", "acc3", "acc4", "acc5", "sum", "range"])
        for i in range(args.rounds):
            # Rotate the order to distribute startup and host load effects.
            values = [1, 5, 10]
            for q in values[i % 3:] + values[:i % 3]:
                row = run(out, f"slice-{q}-run-{i+1}", "priority", q)
                table.writerow([i+1, *row])
                print(i+1, *row, flush=True)


if __name__ == "__main__":
    main()
