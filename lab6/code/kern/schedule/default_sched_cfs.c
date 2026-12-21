#include <default_sched.h>
#include <ready_list.h>

// 简化版 CFS（完全公平调度）调度类（Challenge 2 扩展）。
// 核心思想：为每个进程维护按权重归一化的虚拟运行时间 vruntime，
// 每次总是选择 vruntime 最小的就绪进程；权重越大，每个 tick 给 vruntime 的增量越小，
// 因此长期获得的 CPU 份额与权重成正比。
// 实现上使用 ready_list.h 的链表，pick_next 时线性扫描最小 vruntime（进程数很少时足够），
// 并用单调递增的 rq->min_vruntime 作为"新进程/唤醒进程"的虚拟时间下界，
// 防止长时间睡眠的进程醒来后凭过小的 vruntime 独占 CPU。
//
// 初始化：链表、计数与斜堆指针清零（ready_init），同时把虚拟时间下界 min_vruntime 归零。
static void cfs_init(struct run_queue *rq)
{
    ready_init(rq);
    rq->min_vruntime = 0;
}

// 入队：新创建进程的 vruntime 为 0，若队列已有历史（min_vruntime > 0），
// 则把它的 vruntime 抬升到 min_vruntime，避免"新进程一上来就凭 0 值抢占所有 CPU"。
// 已经运行过、vruntime 不低于下界的进程保留自己的服务量，不重置为 0。
// 这相当于 Linux CFS 中唤醒（place_entity）预处理的一部分。
static void cfs_enqueue(struct run_queue *rq, struct proc_struct *p)
{
    // New tasks start at zero. A returning sleeper keeps any service ahead.
    if (p->vruntime < rq->min_vruntime)
        p->vruntime = rq->min_vruntime;
    ready_append(rq, p);
}

// 线性扫描就绪链表，返回 vruntime 最小的进程（相当于红黑树中缓存的"最左节点"）。
// 队列为空返回 NULL；vruntime 相同时保留先入队者，保证选择结果稳定。
static struct proc_struct *least_service(struct run_queue *rq)
{
    list_entry_t *head = &rq->run_list;
    struct proc_struct *best = NULL;
    for (list_entry_t *e = list_next(head); e != head; e = list_next(e))
    {
        struct proc_struct *p = le2proc(e, run_link);
        if (!best || p->vruntime < best->vruntime)
            best = p;
    }
    return best;
}

// 单调推进 min_vruntime：只允许变大、不会回退，用作新进程/唤醒进程的 vruntime 下界。
static void advance_min(struct run_queue *rq, uint64_t value)
{
    if (value > rq->min_vruntime)
        rq->min_vruntime = value;
}

// 选择 vruntime 最小的就绪进程，并把 min_vruntime 推进到该进程的 vruntime。
// 进入这里时前一运行者已由 schedule() 回队或被移出，因此扫描结果是完整的。
// 返回 NULL 时由框架回退到 idleproc。
static struct proc_struct *cfs_pick_next(struct run_queue *rq)
{
    // At schedule() the previous runner has rejoined the queue or left it.
    struct proc_struct *next = least_service(rq);
    if (next)
        advance_min(rq, next->vruntime);
    return next;
}

// 时钟节拍处理（sched_class_proc_tick 保证不会传入 idleproc）：
//   step = 1024 / weight，权重越大 vruntime 增长越慢；
//   权重超过 1024 时整除结果为 0，此时至少加 1，避免 vruntime 停滞。
// 给当前进程加上 step 后，若就绪队列中存在 vruntime 更小的进程，
//   说明当前进程已经"欠公平"，置 need_resched 请求切换；
// 否则推进 min_vruntime 记录当前已达到的服务水平。
// 注意当前正在运行的进程不在就绪链表中，所以此处比较的是它与队列中的其他进程。
static void cfs_proc_tick(struct run_queue *rq, struct proc_struct *p)
{
    // sched_class_proc_tick excludes idle. One tick is the minimum service.
    uint32_t weight = p->lab6_priority ? p->lab6_priority : 1;
    uint32_t step = 1024U / weight;
    p->vruntime += step ? step : 1;
    struct proc_struct *best = least_service(rq);
    if (best && best->vruntime < p->vruntime)
    {
        advance_min(rq, best->vruntime);
        p->need_resched = 1;
    }
    else
        advance_min(rq, p->vruntime);
}

// CFS 调度类描述符：编译时定义 TEST_CFS 后由 sched_init() 选用（与其它策略宏互斥）。
struct sched_class cfs_sched_class = {
    .name = "CFS_scheduler",
    .init = cfs_init,
    .enqueue = cfs_enqueue,
    .dequeue = ready_remove,
    .pick_next = cfs_pick_next,
    .proc_tick = cfs_proc_tick,
};
