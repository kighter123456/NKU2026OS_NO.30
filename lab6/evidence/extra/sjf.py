"""Set predictions when creating workers, before the first wakeup."""
from order import run

for estimates, work, order in [
    ('8,2,2,0', '8,2,2,1', 'BCAD'),
    ('8,2,2,0', '1,10,2,1', 'BCAD'),
    ('0,0,0,0', '1,2,3,4', 'ABCD'),
]:
    print('estimated ticks', estimates)
    setup = 'static int estimates[] = {' + estimates + '}, arrived;\n'
    wake = '    if (current == initproc) proc->expected_ticks = estimates[arrived++];\n'
    run('SJF', work, order, setup, wake)
