#ifdef SCHED_BENCH
// 调度器基准测试框架（仅在编译时定义 SCHED_BENCH 时编入内核）。
// 目标：用同一组确定性负载（equal/mixed/stagger/weighted，以及 CFS 下的 sleep）
// 对比 FIFO/SJF/RR/Stride/CFS 的响应时间、周转时间、等待时间与切入次数。
// 工作方式：
//   * init_main() 调用 sched_benchmark()，由它创建 3 个内核线程作为被测任务；
//   * 每个任务执行固定次数的忙循环，以 tick 为单位计量运行/等待；
//   * bench_tick() 在每次时钟中断中被调用，负责统计运行/等待 tick、放行到达任务、唤醒睡眠任务；
//   * bench_switch_in() 在 schedule() 真正切换进程前调用，记录首次运行时刻与切入次数；
//   * 最后一个任务结束后唤醒 init，由 init 打印 BENCH/SLEEP 结果并回收子进程。
// 注意：ucore 内核线程不可抢占，worker 只在安全点（每次循环末尾）检查 need_resched 再主动 schedule()。
#include <clock.h>
#include <proc.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sync.h>

// TASKS：每轮负载中的任务数；CHUNKS：每个"工作单元"包含的忙循环次数。
// 一个工作单元约消耗 1 个 tick（估计值按每单元 5 tick 时间片近似换算）。
#define TASKS 3
#define CHUNKS 2000

// 负载描述：名称、每个任务的工作量（units）、到达时刻（arrival，单位 tick）与权重（weight）；
// sleep 标记表示是否运行"B 任务在若干单元后主动睡眠 3 tick"的额外场景。
struct workload {
    const char *name;
    int units[TASKS], arrival[TASKS], weight[TASKS];
    bool sleep;
};

// 内置负载表：
//   equal    : 4/4/4 份工作量，同时到达
//   mixed    : 8/2/1 份工作量（用于观察 SJF 相对 FIFO 的周转优势）
//   stagger  : 4/4/4 份工作量，分别在 0/2/4 tick 到达
//   weighted : 4/4/4 份工作量，权重 1/2/4（用于观察 Stride/CFS 的份额分配）
//   sleep    : 仅 TEST_CFS 或 BENCH_SLEEP_ONLY 编入，B 任务在前三个单元后各睡眠 3 tick。
static const struct workload cases[] = {
#ifndef BENCH_SLEEP_ONLY
    {"equal",    {4,4,4}, {0,0,0}, {1,1,1}},
    {"mixed",    {8,2,1}, {0,0,0}, {1,1,1}},
    {"stagger",  {4,4,4}, {0,2,4}, {1,1,1}},
    {"weighted", {4,4,4}, {0,0,0}, {1,2,4}},
#endif
#if defined(TEST_CFS) || defined(BENCH_SLEEP_ONLY)
    {"sleep",    {4,4,4}, {0,0,0}, {1,1,1}, 1},
#endif
};

// 单个任务的观测数据（均以 tick 为单位，时间相对于该轮 start）：
//   arrival 到达时刻 / first 首次运行时刻 / finish 完成时刻
//   run 实际运行的 tick 数 / wait 就绪等待 tick 数 / switches 被切入次数
//   shared 在第一个任务完成之前获得的 tick 数（用于计算份额）。
struct sample {
    struct proc_struct *p;
    int arrival, first, finish, run, wait, switches, shared;
};

// B 任务的睡眠记录：block 进入睡眠时刻，wake 被时钟唤醒时刻，resume 恢复运行时刻。
// B sleeps after each of its first three units. Log after the timed run.
struct pause {
    int block, wake, resume;
};
static struct pause pauses[3];
static int pause_count;
// 当前轮次的运行状态：jobs 保存各任务观测数据；load 指向当前负载；
// start 记录该轮开始时的 ticks；finished 统计已完成任务数；
// active 为基准测试活动标志（bench_tick/bench_switch_in 仅在活动时统计）。
static struct sample jobs[TASKS];
static const struct workload *load;
static size_t start;
static int finished;
static bool active;

// 放行到达时刻等于 now 的任务：记录其到达时刻并调用 wakeup_proc() 加入运行队列。
static void release(int now)
{
    for (int i = 0; i < TASKS; ++i)
    {
        if (load->arrival[i] == now)
        {
            jobs[i].arrival = now;
            wakeup_proc(jobs[i].p);
        }
    }
}

// 每次时钟中断调用（在调度类的 proc_tick 之前）：
//   1. 统计本 tick：正在运行的任务 run++（首个任务完成前同时 shared++），其他已入队任务 wait++；
//   2. 按到达时刻 now 唤醒新任务；
//   3. 若存在睡眠事件且 now 正好等于其睡眠时长（3 tick），在断言 B 仍处于 SLEEPING 后唤醒它。
// 采用"先结算刚结束的 tick，再处理该 tick 末尾的到达/唤醒"的顺序，使统计数据可精确核对。
// Account the interval that just ended before accepting arrivals at its end.
void bench_tick(void)
{
    if (!active)
        return;
    for (int i = 0; i < TASKS; ++i)
    {
        struct sample *j = &jobs[i];
        if (j->p == current)
        {
            j->run++;
            if (!finished)
                j->shared++;
        }
        else if (j->p->rq)
            j->wait++;
    }
    int now = ticks - start;
    release(now);
    if (pause_count)
    {
        struct pause *last = &pauses[pause_count - 1];
        if (now == last->block + 3)
        {
            assert(jobs[1].p->state == PROC_SLEEPING);
            last->wake = now;
            wakeup_proc(jobs[1].p);
        }
    }
}

// schedule() 选定新进程并即将切换时调用：若新进程是某个被测任务，
// 记录它首次运行的时刻（ticks - start）并累计切入次数。
// 注意 schedule() 只在 next != current 时调用本函数，连续选中同一进程不会计入切入次数。
void bench_switch_in(struct proc_struct *next)
{
    if (!active)
        return;
    for (int i = 0; i < TASKS; ++i)
    {
        struct sample *j = &jobs[i];
        if (next == j->p)
        {
            if (!j->switches)
                j->first = ticks - start;
            j->switches++;
        }
    }
}

// 被测内核线程入口：执行 units * CHUNKS 次忙循环来模拟工作。
// 在 sleep 场景下，任务 B（i == 1）每完成 1 个单元就主动睡眠 3 tick（最多三轮）：
//   置 PROC_SLEEPING 后调用 schedule() 让出 CPU，由 bench_tick 在 3 tick 后唤醒；
//   恢复运行后记录 resume 时刻。
// 每个循环末尾检查 need_resched，模拟用户态从 trap 返回时的调度检查
//   （内核线程不可抢占，必须主动调用 schedule()）。
// 结束时记录完成时刻；最后一个完成的 worker 关闭统计并唤醒正在等待的 initproc，然后退出。
static int worker(void *arg)
{
    int i = (int)(uintptr_t)arg;
    for (int n = 0; n < load->units[i] * CHUNKS; ++n)
    {
        for (volatile int k = 0; k < 10000; ++k)
            ;
        if (load->sleep && i == 1 && (n + 1) % CHUNKS == 0 && pause_count < 3)
        {
            bool saved;
            local_intr_save(saved);
            struct pause *event = &pauses[pause_count++];
            event->block = ticks - start;
            current->state = PROC_SLEEPING;
            schedule();
            event->resume = ticks - start;
            local_intr_restore(saved);
        }
        // Kernel threads have no user-mode trap return. Poll at a safe point.
        if (current->need_resched)
            schedule();
    }
    intr_disable();
    jobs[i].finish = ticks - start;
    if (++finished == TASKS)
    {
        active = 0;
        wakeup_proc(initproc);
    }
    do_exit(0);
    panic("benchmark worker returned");
}

// 运行一轮指定负载并打印结果：
//   1. 创建 3 个内核线程（SCHED_BENCH 下从 init 创建的新线程保持 PROC_SLEEPING，不自动入队）；
//   2. 在它们首次运行前设置权重（lab6_priority）与 SJF 估计（expected_ticks = 5 * units）；
//   3. init 自己置为 SLEEPING 并 schedule()，放行 arrival == 0 的任务，等待最后一个 worker 将其唤醒；
//   4. 打印 SLEEP 与 BENCH 行，并用断言校验守恒关系：
//        运行 + 等待 + 睡眠 == 完成时刻 - 到达时刻；
//   5. 用 do_wait 回收每个 worker。
static void run_case(const struct workload *test, int round)
{
    load = test;
    memset(jobs, 0, sizeof(jobs));
    finished = pause_count = 0;
    for (int i = 0; i < TASKS; ++i)
    {
        int pid = kernel_thread(worker, (void *)(uintptr_t)i, 0);
        assert(pid > 0);
        struct proc_struct *p = jobs[i].p = find_proc(pid);
        assert(p && p->state == PROC_SLEEPING && !p->rq);
        p->lab6_priority = load->weight[i];
        p->expected_ticks = 5 * load->units[i];
    }

    bool saved;
    local_intr_save(saved);
    current->state = PROC_SLEEPING;
    current->wait_state = 0; // Only the last worker wakes the launcher.
    start = ticks;
    active = 1;
    release(0);
    schedule();
    local_intr_restore(saved);
    assert(!active && finished == TASKS);
    assert(pause_count == (test->sleep ? 3 : 0));
    int blocked = 0;
    for (int k = 0; k < pause_count; ++k)
    {
        struct pause *event = &pauses[k];
        assert(event->wake == event->block + 3 && event->resume >= event->wake);
        blocked += event->wake - event->block;
        cprintf("SLEEP %d B %d %d %d\n", round, event->block, event->wake, event->resume);
    }
    for (int i = 0; i < TASKS; ++i)
    {
        struct sample *j = &jobs[i];
        assert(j->switches && j->run + j->wait + (i == 1 ? blocked : 0) == j->finish - j->arrival);
        cprintf("BENCH %s %d %c %d %d %d %d %d %d %d\n",
                test->name, round, 'A' + i, j->arrival, j->first, j->finish,
                j->run, j->wait, j->switches, j->shared);
        assert(do_wait(j->p->pid, NULL) == 0);
    }
}

// 基准测试总入口（由 init_main() 调用）：对每种负载重复 3 轮，减少单次运行的偶然误差。
void sched_benchmark(void)
{
    for (int round = 1; round <= 3; ++round)
        for (int i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
            run_case(&cases[i], round);
}
#endif
