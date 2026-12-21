#include <default_sched.h>
#include <ready_list.h>

// 短作业优先（SJF，非抢占）调度类（Challenge 1 扩展）。
// 就绪队列仍按到达顺序保存，pick_next 时线性扫描，选择预计运行时间最短的进程。
// 预计时间来自 proc->expected_ticks（由内核基准测试在放行任务前设置；用户态进程
// 没有设置该估计的系统调用，此时估计视为"未知"，算法退化为按到达顺序的 FIFO）。
//
// 选择预计运行时间最短的进程；expected_ticks == 0 表示估计未知。
// 比较规则：
//   * 已知估计的进程优先于估计未知的进程；
//   * 两者都已知时取估计值更小者；
//   * 估计值相同（包括都未知）时不替换已选中的 best，从而保留最早到达者，保证结果稳定。
// 队列为空时返回 NULL。
static struct proc_struct *sjf_pick_next(struct run_queue *rq)
{
    struct proc_struct *best = NULL;
    list_entry_t *head = &rq->run_list;
    for (list_entry_t *e = list_next(head); e != head; e = list_next(e))
    {
        struct proc_struct *p = le2proc(e, run_link);
        // Keep the earliest arrival on ties, including two unknown estimates.
        if (best == NULL || (p->expected_ticks &&
            (!best->expected_ticks || p->expected_ticks < best->expected_ticks)))
        {
            best = p;
        }
    }
    return best;
}

// SJF 调度类描述符：编译时定义 TEST_SJF 后由 sched_init() 选用。
struct sched_class sjf_sched_class = {
    .name = "SJF_scheduler",
    .init = ready_init,
    .enqueue = ready_append,
    .dequeue = ready_remove,
    .pick_next = sjf_pick_next,
    .proc_tick = nonpreemptive_tick,
};
