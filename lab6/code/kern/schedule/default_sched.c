#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function2 2412267
// Round Robin（时间片轮转）调度类。
// 就绪进程按入队顺序组织在 rq->run_list 环状链表中：
//   * 新就绪或被抢占的进程从队尾入队（list_add_before(&rq->run_list, ...) 即尾插）；
//   * 每次调度取队首进程，schedule() 随后把它从队列中摘出；
//   * 时钟中断每 tick 递减当前进程的 time_slice，减到 0 时置 need_resched 请求切换。
// RR 不区分优先级，所有就绪进程按时间片平等轮转。
//
// 初始化 RR 运行队列：链表置空、计数清零、斜堆指针置空（避免切换策略后残留脏值）。
// 框架已把 max_time_slice 设为 MAX_TIME_SLICE，这里对非法值（<=0）做兜底处理。
static void RR_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->proc_num = 0;
    rq->lab6_run_pool = NULL;
    if (rq->max_time_slice <= 0)
    {
        rq->max_time_slice = MAX_TIME_SLICE;
    }
}

// 入队：把进程挂到 run_list 队尾（list_add_before(头, 节点) 实现尾插）。
// 断言保证同一进程不会被重复入队（未入队时 rq 为 NULL 且 run_link 为空链表）。
// 剩余时间片无效（<=0）或超过上限时重置为 max_time_slice；若进程因 yield/阻塞主动让出，
// 保留尚未用完的时间片，下次被选中时继续享受剩余额度。
// 同时维护 proc->rq 与 rq->proc_num，保证队列状态与进程状态一致。
static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL && list_empty(&proc->run_link));

    // Yielding or blocking early preserves the unused part of the quantum.
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    list_add_before(&rq->run_list, &proc->run_link);
    proc->rq = rq;
    rq->proc_num++;
}

// 出队：从 run_list 摘除并重新初始化链表节点，清空 rq 指针并递减计数。
// 断言保证只能从进程当前所在的队列移除，且队列计数不会减成负数。
static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && !list_empty(&proc->run_link));
    assert(rq->proc_num > 0);
    list_del_init(&proc->run_link);
    proc->rq = NULL;
    rq->proc_num--;
}

// 选择下一个进程：队列为空返回 NULL（由 schedule() 回退到 idleproc）；
// 否则返回队首。这里只读不摘链——schedule() 会统一调用 dequeue 把它移出队列，
// 因此即使再次选中当前进程，也不会出现"正在运行的进程还留在队列里"的情况。
static struct proc_struct *RR_pick_next(struct run_queue *rq)
{
    if (list_empty(&rq->run_list))
    {
        return NULL;
    }
    // schedule() removes the selected process through RR_dequeue.
    return le2proc(list_next(&rq->run_list), run_link);
}

// 时间片记账（每次时钟中断调用）：仅在还有剩余时间片时递减，减到 0 时置 need_resched，
// 由 trap 返回用户态前的检查触发 schedule()。中断上下文里只做最小工作，不直接切换进程。
static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice > 0)
    {
        proc->time_slice--;
    }
    if (proc->time_slice == 0)
    {
        proc->need_resched = 1;
    }
}

// RR 调度类描述符：sched_init() 在定义 TEST_RR 时把 sched_class 指向它。
struct sched_class default_sched_class = {
    .name = "RR_scheduler",
    .init = RR_init,
    .enqueue = RR_enqueue,
    .dequeue = RR_dequeue,
    .pick_next = RR_pick_next,
    .proc_tick = RR_proc_tick,
};
