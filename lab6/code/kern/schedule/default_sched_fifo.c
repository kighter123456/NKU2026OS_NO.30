#include <default_sched.h>
#include <ready_list.h>

// 先来先服务（FIFO，非抢占）调度类（Challenge 1 扩展）。
// 直接复用 ready_list.h 的链表维护：按到达顺序入队，总是运行队首进程，
// 直到它主动让出（yield）、阻塞或退出；时钟中断不会抢占它（nonpreemptive_tick 为空）。
//
// 选择下一个进程：返回队首（最早到达的就绪进程），队列为空返回 NULL。
// 与 RR 相同只读不摘链，schedule() 会随即调用 dequeue 把它移出队列。
static struct proc_struct *fifo_pick_next(struct run_queue *rq)
{
    list_entry_t *head = &rq->run_list;
    return list_empty(head) ? NULL : le2proc(list_next(head), run_link);
}

// FIFO 调度类描述符：编译时定义 TEST_FIFO 后由 sched_init() 选用。
struct sched_class fifo_sched_class = {
    .name = "FIFO_scheduler",
    .init = ready_init,
    .enqueue = ready_append,
    .dequeue = ready_remove,
    .pick_next = fifo_pick_next,
    .proc_tick = nonpreemptive_tick,
};
