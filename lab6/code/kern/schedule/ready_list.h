#ifndef __KERN_SCHEDULE_READY_LIST_H__
#define __KERN_SCHEDULE_READY_LIST_H__

#include <assert.h>
#include <proc.h>
#include <sched.h>

// FIFO / SJF / CFS 等"按到达顺序保存、pick_next 时再挑"的调度策略共用的链表操作。
// 把各策略中重复的初始化/入队/出队抽取到这里，避免每份调度类各写一遍队列维护逻辑。
// 约定：链表节点使用 proc->run_link，run_list 为哨兵头，
//       list_add_before(&rq->run_list, node) 等价于尾插（保持到达顺序）；
//       proc->rq 指向进程所在的运行队列，未入队时为 NULL；proc_num 为队列中进程数。
//
// 初始化空就绪队列：链表置空、计数清零，并清空斜堆指针（这些策略不使用斜堆）。
// Shared by policies that select from a stable arrival-ordered list.
static inline void ready_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->proc_num = 0;
    rq->lab6_run_pool = NULL;
}

// 追加到队尾（保持到达顺序）：断言进程当前不在任何运行队列中，防止重复入队。
static inline void ready_append(struct run_queue *rq, struct proc_struct *p)
{
    assert(p->rq == NULL && list_empty(&p->run_link));
    list_add_before(&rq->run_list, &p->run_link);
    p->rq = rq;
    rq->proc_num++;
}

// 从队列中移除指定进程：断言它确实在当前队列中，摘链后重新初始化节点并递减计数。
static inline void ready_remove(struct run_queue *rq, struct proc_struct *p)
{
    assert(p->rq == rq && rq->proc_num && !list_empty(&p->run_link));
    list_del_init(&p->run_link);
    p->rq = NULL;
    rq->proc_num--;
}

// 非抢占策略（FIFO、SJF）的时钟节拍处理：这些策略一旦运行就一直占有 CPU，
// 不因时间片耗尽请求重新调度，因此这里什么也不做（保留函数以接入 sched_class 接口）。
// 进程主动 yield 或阻塞时仍会经由通用 schedule() 触发切换。
static inline void nonpreemptive_tick(struct run_queue *rq, struct proc_struct *p)
{
    // Explicit yield and blocking are handled by the common scheduler.
}

#endif
