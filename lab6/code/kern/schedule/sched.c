#include <list.h>
#include <sync.h>
#include <proc.h>
#include <sched.h>
#include <stdio.h>
#include <assert.h>
#include <default_sched.h>

// the list of timer
static list_entry_t timer_list;

// 当前生效的调度类，只在 sched_init() 中根据编译选项确定一次，此后只读。
static struct sched_class *sched_class;

// 指向全局运行队列（静态变量 __rq），所有调度类共用这一个实例。
static struct run_queue *rq;

// 以下三个内联函数是对调度类接口的薄封装：通用调度流程只与调度类指针交互，
// 不关心具体是 RR、Stride 还是扩展策略；入队/出队要求进程处于"未入队/已入队"的一致状态。
// 把可运行进程放入运行队列；idleproc 永不入队（队列为空时 schedule() 会显式回退到它）。
static inline void
sched_class_enqueue(struct proc_struct *proc)
{
    if (proc != idleproc)
    {
        sched_class->enqueue(rq, proc);
    }
}

// 把进程从运行队列移除，调用者保证它确实在运行队列中。
static inline void
sched_class_dequeue(struct proc_struct *proc)
{
    sched_class->dequeue(rq, proc);
}

// 询问调度类下一个要运行的进程；返回 NULL 表示当前没有就绪进程。
static inline struct proc_struct *
sched_class_pick_next(void)
{
    return sched_class->pick_next(rq);
}

// 时钟中断的节拍入口：先让基准测试统计本 tick（若启用），再把节拍交给当前调度类。
// 普通进程由调度类的 proc_tick 消耗时间片/更新虚拟时间并可能置 need_resched；
// idleproc 没有时间片概念，直接置 need_resched 让 cpu_idle() 继续尝试寻找就绪进程。
void sched_class_proc_tick(struct proc_struct *proc)
{
#ifdef SCHED_BENCH
    bench_tick();
#endif
    if (proc != idleproc)
    {
        sched_class->proc_tick(rq, proc);
    }
    else
    {
        proc->need_resched = 1;
    }
}

// 全局唯一的运行队列（位于 BSS，启动时全部为 0），sched_init() 把 rq 指向它。
static struct run_queue __rq;

// 初始化调度框架：
//   1. 清空 timer_list；
//   2. 按编译选项选择调度类——默认 Stride（最终要求），扩展测试可用
//      -DTEST_FIFO / -DTEST_SJF / -DTEST_RR / -DTEST_CFS 切换，多个同时定义会编译报错；
//   3. 设置最大时间片 MAX_TIME_SLICE，并调用所选调度类的 init(rq) 初始化运行队列。
// 该函数在 init.c 的 kern_init() 中先于 proc_init() 调用，保证后续进程入队时框架已就绪。
void sched_init(void)
{
    list_init(&timer_list);

#if defined(TEST_FIFO) + defined(TEST_SJF) + defined(TEST_RR) + defined(TEST_CFS) > 1
#error "Select only one scheduling policy"
#endif
#if defined(TEST_FIFO)
    sched_class = &fifo_sched_class;
#elif defined(TEST_SJF)
    sched_class = &sjf_sched_class;
#elif defined(TEST_RR)
    sched_class = &default_sched_class;
#elif defined(TEST_CFS)
    sched_class = &cfs_sched_class;
#else
    sched_class = &stride_sched_class;
#endif

    rq = &__rq;
    rq->max_time_slice = MAX_TIME_SLICE;
    sched_class->init(rq);

    cprintf("sched class: %s\n", sched_class->name);
}

// 唤醒进程：在关中断保护下，把非 RUNNABLE 的进程置为 RUNNABLE 并按调度类入队。
//   * 若 proc 就是当前正在运行的进程，则只改状态不入队——运行中的进程本就不在运行队列中；
//   * 对已经 RUNNABLE 的进程重复唤醒只告警，避免同一进程被重复入队破坏队列不变量；
//   * 唤醒时清零 wait_state，表示等待的事件已经发生。
void wakeup_proc(struct proc_struct *proc)
{
    assert(proc->state != PROC_ZOMBIE);
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        if (proc->state != PROC_RUNNABLE)
        {
            proc->state = PROC_RUNNABLE;
            proc->wait_state = 0;
            if (proc != current)
            {
                sched_class_enqueue(proc);
            }
        }
        else
        {
            warn("wakeup runnable process.\n");
        }
    }
    local_intr_restore(intr_flag);
}

//lab4: 2414067 - adapt schedule to the Lab 6 scheduling class interface.
// 通用调度流程（与具体算法无关，Lab 6 通过调度类接口驱动具体策略）：
//   1. 清除当前进程的 need_resched；
//   2. 若当前进程仍处于 PROC_RUNNABLE，把它交还给调度类重新入队（保留时间片/累计值）；
//   3. 调用 pick_next 选出下一进程，并立即 dequeue 把它从运行队列摘出：
//      使"正在运行的进程不在运行队列中"成为所有调度类共同遵守的不变量；
//   4. 队列为空（pick_next 返回 NULL）则回退到 idleproc；
//   5. 递增被选中进程的 runs 计数，若换了进程则（启用 bench 时先记录）调用 proc_run 切换上下文。
// 全程持有 local_intr_save 关闭的中断，避免时钟中断在本核上并发修改运行队列。
void schedule(void)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    current->need_resched = 0;
    if (current->state == PROC_RUNNABLE)
    {
        sched_class_enqueue(current);
    }

    // A running process is never on the queue, even if it wins another turn.
    struct proc_struct *next = sched_class_pick_next();
    if (next != NULL)
    {
        sched_class_dequeue(next);
    }
    else
    {
        next = idleproc;
    }

    next->runs++;
    if (next != current)
    {
#ifdef SCHED_BENCH
        bench_switch_in(next);
#endif
        proc_run(next);
    }
    local_intr_restore(intr_flag);
}
