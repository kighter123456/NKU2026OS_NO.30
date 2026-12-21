#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>
#include <stdio.h>

//lab6 function3 2411520
// Stride（步长）调度类（Lab 6 功能模块三）。
// 每个可运行进程维护一个虚拟时间 lab6_stride：权重（lab6_priority）越大，
// 步长 step = BIG_STRIDE / weight 越小，被选中时 stride 增长越慢，
// 于是更频繁地成为"最小 stride"进程；长期运行后各进程被选中的次数近似正比于权重。
// 就绪进程由 libs/skew_heap.h 的斜堆（自适应二叉堆）组织，堆根即 stride 最小者，
// 插入、删除、取最小均为均摊 O(log n)，避免每次调度扫描整个就绪链表。

// 最大步长，取 uint32_t 能表示的有符号数最大值 2^31-1。
// 只要任意两个 stride 的极差不超过 BIG_STRIDE（< 2^31），利用无符号回绕后的有符号差值
// 就能正确判断溢出后谁更小，因此比较函数必须采用"无符号相减再转 int32_t"的方式。
#define BIG_STRIDE 0x7FFFFFFFU

// 斜堆比较器：a 的 stride 小于 b 返回 -1，相等返回 0，否则返回 1。
// 直接比较 uint32_t 在数值回绕后会得到错误顺序：先做无符号减法，再把差值解释为 int32_t，
// 真实差距小于 2^31 时其符号位就是正确的大小关系（例如 0xfffffff0 先于 0x10）。
// 注意 skew_heap_merge() 只判断返回值是否等于 -1，因此必须归一化为 -1/0/1，而不能直接返回差值。
static int proc_stride_comp_f(void *a, void *b)
{
    const struct proc_struct *pa = le2proc(a, lab6_run_pool);
    const struct proc_struct *pb = le2proc(b, lab6_run_pool);

    // Modular order is unambiguous when the true gap is less than 2^31.
    // skew_heap_merge tests for exactly -1, not an arbitrary negative value.
    int32_t diff = (int32_t)(pa->lab6_stride - pb->lab6_stride);
    return (diff > 0) - (diff < 0);
}

// 初始化 Stride 运行队列：链表与计数清零，斜堆根（优先队列头）置空。
// 斜堆为空用 NULL 表示；每个进程的 lab6_run_pool 节点静态嵌在 PCB 中，不需要额外分配。
// 同时对非法的 max_time_slice 做兜底处理。
static void stride_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    if (rq->max_time_slice <= 0)
    {
        rq->max_time_slice = MAX_TIME_SLICE;
    }
}

// 入队：保留有效的剩余时间片（无效或超过上限时重置为 max_time_slice），
// 把进程的 lab6_run_pool 节点插入斜堆，并维护 proc->rq 与 rq->proc_num。
// 特意不重置 lab6_stride：进程因 yield/阻塞再次入队时仍保留此前累计的虚拟时间，
// 使已经获得较多 CPU 的进程不会因为一次阻塞就重新获得全部优势。
// assert 防止重复入队；skew_heap_insert() 内部会先初始化节点指针，无需调用者手工清空。
static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL);
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }

    // Keep the accumulated stride across yields and time slice expiration.
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool, &proc->lab6_run_pool,
                                        proc_stride_comp_f);
    proc->rq = rq;
    rq->proc_num++;
}

// 出队：从斜堆中删除进程节点并回写新的堆根，再把节点重新初始化为孤立状态，
// 清空 rq 指针并递减计数。断言保证该进程确实属于当前运行队列且堆非空。
static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && rq->lab6_run_pool != NULL && rq->proc_num > 0);
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool, &proc->lab6_run_pool,
                                        proc_stride_comp_f);
    skew_heap_init(&proc->lab6_run_pool);
    proc->rq = NULL;
    rq->proc_num--;
}

// 选择 stride 最小的进程（斜堆根）并立即为其累加一次步长：
//   weight = lab6_priority ? lab6_priority : 1  （优先级 0 按最低权重 1 处理）
//   step   = BIG_STRIDE / weight                （权重越大步长越小）
//   优先级大于 BIG_STRIDE 时整除结果为 0，此时至少加 1，避免步长为 0 导致虚拟时间不增长。
// 与 RR 相同，堆根节点不在这里删除：schedule() 会紧接着调用 stride_dequeue() 将其摘除，
// 因此此刻更新其 lab6_stride 不会影响斜堆的堆序（该节点马上离开堆）。
static struct proc_struct *stride_pick_next(struct run_queue *rq)
{
    if (rq->lab6_run_pool == NULL)
    {
        return NULL;
    }

    struct proc_struct *proc = le2proc(rq->lab6_run_pool, lab6_run_pool);
    uint32_t weight = proc->lab6_priority ? proc->lab6_priority : 1;
    uint32_t step = BIG_STRIDE / weight;
    // schedule() removes this root immediately, before any other heap operation.
    proc->lab6_stride += step ? step : 1;
    return proc;
}

// 时间片记账（每次时钟中断调用）：每 tick 递减剩余时间片，减到 0 时置 need_resched。
// Stride 的时间片策略与 RR 相同（每个进程一次最多连续运行 max_time_slice 个 tick），
// 真正的切换发生在 trap 返回用户态前检查 need_resched 并调用 schedule() 时。
static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc)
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

// Stride 调度类描述符：sched_init() 在未定义任何 TEST_* 宏时默认选用它。
struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init,
    .enqueue = stride_enqueue,
    .dequeue = stride_dequeue,
    .pick_next = stride_pick_next,
    .proc_tick = stride_proc_tick,
};
