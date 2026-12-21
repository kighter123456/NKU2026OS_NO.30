"""Build each policy in isolation and export per-task samples and three-run summaries."""
import csv
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from statistics import mean

SOURCE = Path(__file__).resolve().parents[2] / 'code'
POLICIES = ['FIFO', 'SJF', 'RR', 'stride']
CASES = ['equal', 'mixed', 'stagger', 'weighted']
FIELDS = 'case round task arrival first finish run wait switches shared'.split()


def boot(policy, out, sleep_only=False):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / 'code'
        shutil.copytree(SOURCE, root, ignore=shutil.ignore_patterns('bin', 'obj'))
        flags = '-DSCHED_BENCH' + ('' if policy == 'stride' else ' -DTEST_' + policy)
        if sleep_only:
            flags += ' -DBENCH_SLEEP_ONLY'
        subprocess.run(['make', '-j4', 'DEFS=' + flags], cwd=root, check=True,
                       stdout=subprocess.DEVNULL)
        result = subprocess.run(['make', 'qemu'], cwd=root, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=90, check=True)
        log = result.stdout.decode(errors='replace')
        assert f'sched class: {policy}_scheduler' in log and 'init check memory pass.' in log, log[-1000:]
        lines = [line for line in log.splitlines() if line.startswith('BENCH ')]
        events = [line for line in log.splitlines() if line.startswith('SLEEP ')]
        if sleep_only or policy == 'CFS':
            assert len(events) == 9
            (out / (policy + '-sleep.log')).write_text('\n'.join(events) + '\n')
        (out / (policy + '.log')).write_text('\n'.join(lines) + '\n')
        return lines, events


def write_table(path, rows):
    with path.open('w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=rows[0], lineterminator='\n')
        w.writeheader()
        w.writerows(rows)


def summarize(policy, lines, events, cases):
    blocked = {}
    for event in events:
        _, n, task, block, wake, resume = event.split()
        assert int(wake) - int(block) == 3 and int(resume) >= int(wake)
        key = (int(n), task)
        blocked[key] = blocked.get(key, 0) + int(wake) - int(block)
    if 'sleep' in cases:
        assert blocked == {(n, 'B'): 9 for n in (1, 2, 3)}
    assert len(lines) == 9 * len(cases)
    rows = []
    for line in lines:
        fields = line.split()[1:]
        assert len(fields) == len(FIELDS)
        row = dict(zip(FIELDS, [v if k in ('case', 'task') else int(v)
                                for k, v in zip(FIELDS, fields)]))
        row['response'] = row['first'] - row['arrival']
        row['turnaround'] = row['finish'] - row['arrival']
        row['blocked'] = blocked.get((row['round'], row['task']), 0) if row['case'] == 'sleep' else 0
        assert row['response'] >= 0
        assert row['turnaround'] == row['wait'] + row['run'] + row['blocked']
        rows.append(dict(policy=policy, **row))
    metrics = []
    for case in cases:
        rounds = []
        for n in (1, 2, 3):
            group = [r for r in rows if r['case'] == case and r['round'] == n]
            assert [r['task'] for r in group] == list('ABC')
            assert [r['arrival'] for r in group] == ([0, 2, 4] if case == 'stagger' else [0]*3)
            elapsed = max(r['finish'] for r in group)
            stats = {k: mean(r[k] for r in group) for k in ('response', 'turnaround', 'wait', 'run')}
            stats['switches'] = sum(r['switches'] for r in group)
            stats['throughput'] = 3 / elapsed
            shared = sum(r['shared'] for r in group)
            for r in group:
                stats['share_' + r['task']] = r['shared'] / shared
            rounds.append(stats)
        result = dict(policy=policy, case=case)
        for k in rounds[0]:
            values = [s[k] for s in rounds]
            result[k] = round(mean(values), 5)
            result[k + '_range'] = round(max(values) - min(values), 5)
        metrics.append(result)
    return rows, metrics


if __name__ == '__main__':
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    samples, results = [], []
    cfs = '--cfs' in sys.argv
    for policy in (['CFS', 'RR'] if cfs else POLICIES):
        cases = CASES if not cfs else (CASES + ['sleep'] if policy == 'CFS' else ['sleep'])
        rows, summary = summarize(policy, *boot(policy, out, cfs and policy == 'RR'), cases)
        print(policy, 'PASS', len(rows), flush=True)
        samples.extend(rows)
        results.extend(summary)
    write_table(out / 'tasks.csv', samples)
    write_table(out / 'summary.csv', results)
