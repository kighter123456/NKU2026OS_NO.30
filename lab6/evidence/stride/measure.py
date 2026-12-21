"""Observe selection counts in disposable copies of the priority kernel."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parents[2] / 'code'


def measure(ms, output):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp) / 'code'
        shutil.copytree(SOURCE, work, ignore=shutil.ignore_patterns('obj', 'bin', '.git'))
        if ms != 2000:
            test = work / 'user/priority.c'
            text = test.read_text()
            assert text.count('#define MAX_TIME  2000\n') == 1
            test.write_text(text.replace('#define MAX_TIME  2000\n', f'#define MAX_TIME  {ms}\n'))

        proc = work / 'kern/process/proc.c'
        anchor = 'int do_exit(int error_code)\n{'
        trace = r'''
    if (current->pid >= 3 && current->pid <= 7)
        cprintf("exit pid %d weight %d runs %d\n", current->pid,
                current->lab6_priority, current->runs);
'''
        code = proc.read_text()
        assert code.count(anchor) == 1
        proc.write_text(code.replace(anchor, anchor + trace))
        subprocess.run(['make', 'build-priority'], cwd=work, check=True, stdout=subprocess.DEVNULL)
        run = subprocess.run(['timeout', '45', 'make', 'qemu'], cwd=work,
                             stdin=subprocess.DEVNULL, capture_output=True)
        output.write_bytes(run.stdout)
        run.check_returncode()
        assert b'sched class: stride_scheduler' in run.stdout
        assert b'init check memory pass.' in run.stdout and b'panic' not in run.stdout
        runs = sorted(re.findall(rb'exit pid (\d+) weight (\d+) runs (\d+)', run.stdout))
        rows = re.findall(rb'main: pid (\d+), acc (\d+), time (\d+)', run.stdout)
        assert len(runs) == len(rows) == 5 and int(rows[0][1]) > 0
        for i, ((pid, weight, count), (child, acc, time)) in enumerate(zip(runs, rows)):
            assert pid == child and int(weight) == i + 1 and int(time) > ms
            print(ms, int(pid), int(weight), int(count), int(acc), round(int(acc)/int(rows[0][1]), 3))


if __name__ == '__main__':
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for ms in (2000, 20000):
        measure(ms, out / f'priority-{ms}.log')
