#ifndef __KERN_SCHEDULE_SCHED_H__
#define __KERN_SCHEDULE_SCHED_H__

#include <defs.h>
#include <list.h>
#include <skew_heap.h>

// 默认时间片长度（单位：时钟 tick，本实验一个 tick 约 10ms）。
// RR/Stride 用它作为进程一次连续运行的最大额度，调度类 init 在字段非法时会回退到该值。
#define MAX_TIME_SLICE 5

struct proc_struct;

struct run_queue;

// 调度类（sched_class）把"下一进程选谁"的策略从内核通用调度流程中解耦出来。
// 内核只通过下面这组函数指针操作运行队列，因此 sched_init() 改一个指针即可切换算法：
//   init      : 选定调度类后调用一次，初始化运行队列（链表/斜堆/计数/下界等）；
//   enqueue   : 进程变为可运行（wakeup_proc）或重新可运行（schedule）时放入运行队列；
//   dequeue   : 进程被选中即将运行（schedule）或离开可运行状态时移出运行队列；
//   pick_next : 选出下一个应运行的进程，队列为空返回 NULL（框架回退到 idleproc）；
//   proc_tick : 每次时钟中断由 sched_class_proc_tick() 调用，消耗时间片/记账并按需置 need_resched。
// The introduction of scheduling classes is borrrowed from Linux, and makes the
// core scheduler quite extensible. These classes (the scheduler modules) encapsulate
// the scheduling policies.
struct sched_class
{
    // the name of sched_class
    const char *name;
    // Init the run queue
    void (*init)(struct run_queue *rq);
    // put the proc into runqueue, and this function must be called with rq_lock
    void (*enqueue)(struct run_queue *rq, struct proc_struct *proc);
    // get the proc out runqueue, and this function must be called with rq_lock
    void (*dequeue)(struct run_queue *rq, struct proc_struct *proc);
    // choose the next runnable task
    struct proc_struct *(*pick_next)(struct run_queue *rq);
    // dealer of the time-tick
    void (*proc_tick)(struct run_queue *rq, struct proc_struct *proc);
    /* for SMP support in the future
     *  load_balance
     *     void (*load_balance)(struct rq* rq);
     *  get some proc from this rq, used in load_balance,
     *  return value is the num of gotten proc
     *  int (*get_proc)(struct rq* rq, struct proc* procs_moved[]);
     */
};

// 全局运行队列（单核环境下只有一个实例 __rq，见 sched.c）。
// 不同调度算法用不同结构组织就绪进程，未使用的字段同样会被初始化，避免切换策略后残留脏状态：
//   * RR/FIFO/SJF/CFS 使用 run_list 环形链表；
//   * Stride 使用 lab6_run_pool 指向的斜堆（优先队列）根节点；
//   * CFS 额外维护 min_vruntime，作为新进程/唤醒进程虚拟时间的单调下界。
struct run_queue
{
    list_entry_t run_list;
    unsigned int proc_num;
    int max_time_slice;
    uint64_t min_vruntime; // monotone lower bound for CFS placement
    // For lab6 only
    skew_heap_entry_t *lab6_run_pool;
};

// 可选的调度器基准测试接口（编译时定义 SCHED_BENCH 才启用，见 sched_bench.c）。
// sched_benchmark() 由 init_main() 调用；bench_tick()/bench_switch_in() 由 sched.c
// 分别在时钟节拍处理与进程切换前回调，用于统计运行/等待 tick 与切入次数。
#ifdef SCHED_BENCH
void sched_benchmark(void);
void bench_tick(void);
void bench_switch_in(struct proc_struct *next);
#endif

// sched_init()           : 选定调度类并初始化全局运行队列（kern_init 中早于 proc_init 调用）；
// wakeup_proc()          : 将睡眠/未初始化进程置为 RUNNABLE 并加入运行队列；
// schedule()             : 通用调度入口：当前进程回队 -> 选下一进程并出队 -> 切换上下文；
// sched_class_proc_tick(): 时钟中断节拍入口，把 tick 交给当前调度类（idleproc 直接请求重调度）。
void sched_init(void);
void wakeup_proc(struct proc_struct *proc);
void schedule(void);
void sched_class_proc_tick(struct proc_struct *proc);
#endif /* !__KERN_SCHEDULE_SCHED_H__ */
