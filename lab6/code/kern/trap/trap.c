#include <defs.h>
#include <mmu.h>
#include <memlayout.h>
#include <clock.h>
#include <trap.h>
#include <riscv.h>
#include <stdio.h>
#include <assert.h>
#include <console.h>
#include <vmm.h>
#include <kdebug.h>
#include <unistd.h>
#include <syscall.h>
#include <error.h>
#include <sched.h>
#include <sync.h>
#include <sbi.h>
#include <proc.h>

/* idt_init - initialize IDT to each of the entry points in kern/trap/vectors.S */
void idt_init(void)
{
    extern void __alltraps(void);
    /* Set sscratch register to 0, indicating to exception vector that we are
     * presently executing in the kernel */
    write_csr(sscratch, 0);
    /* Set the exception vector address */
    write_csr(stvec, &__alltraps);
    /* Allow kernel to access user memory */
    set_csr(sstatus, SSTATUS_SUM);
}

/* trap_in_kernel - test if trap happened in kernel */
bool trap_in_kernel(struct trapframe *tf)
{
    return (tf->status & SSTATUS_SPP) != 0;
}

void print_trapframe(struct trapframe *tf)
{
    cprintf("trapframe at %p\n", tf);
    print_regs(&tf->gpr);
    cprintf("  status   0x%08x\n", tf->status);
    cprintf("  epc      0x%08x\n", tf->epc);
    cprintf("  tval 0x%08x\n", tf->tval);
    cprintf("  cause    0x%08x\n", tf->cause);
}

void print_regs(struct pushregs *gpr)
{
    cprintf("  zero     0x%08x\n", gpr->zero);
    cprintf("  ra       0x%08x\n", gpr->ra);
    cprintf("  sp       0x%08x\n", gpr->sp);
    cprintf("  gp       0x%08x\n", gpr->gp);
    cprintf("  tp       0x%08x\n", gpr->tp);
    cprintf("  t0       0x%08x\n", gpr->t0);
    cprintf("  t1       0x%08x\n", gpr->t1);
    cprintf("  t2       0x%08x\n", gpr->t2);
    cprintf("  s0       0x%08x\n", gpr->s0);
    cprintf("  s1       0x%08x\n", gpr->s1);
    cprintf("  a0       0x%08x\n", gpr->a0);
    cprintf("  a1       0x%08x\n", gpr->a1);
    cprintf("  a2       0x%08x\n", gpr->a2);
    cprintf("  a3       0x%08x\n", gpr->a3);
    cprintf("  a4       0x%08x\n", gpr->a4);
    cprintf("  a5       0x%08x\n", gpr->a5);
    cprintf("  a6       0x%08x\n", gpr->a6);
    cprintf("  a7       0x%08x\n", gpr->a7);
    cprintf("  s2       0x%08x\n", gpr->s2);
    cprintf("  s3       0x%08x\n", gpr->s3);
    cprintf("  s4       0x%08x\n", gpr->s4);
    cprintf("  s5       0x%08x\n", gpr->s5);
    cprintf("  s6       0x%08x\n", gpr->s6);
    cprintf("  s7       0x%08x\n", gpr->s7);
    cprintf("  s8       0x%08x\n", gpr->s8);
    cprintf("  s9       0x%08x\n", gpr->s9);
    cprintf("  s10      0x%08x\n", gpr->s10);
    cprintf("  s11      0x%08x\n", gpr->s11);
    cprintf("  t3       0x%08x\n", gpr->t3);
    cprintf("  t4       0x%08x\n", gpr->t4);
    cprintf("  t5       0x%08x\n", gpr->t5);
    cprintf("  t6       0x%08x\n", gpr->t6);
}

//lab6 function1-2 2414067 update interrupt_handler
// 中断处理入口：tf->cause 最高位为 1 表示中断，屏蔽最高位后的 cause 用于区分中断类型。
// Lab 6 关注时钟中断分支（IRQ_S_TIMER），它是抢占式调度的驱动源。
void interrupt_handler(struct trapframe *tf)
{
    uintptr_t cause = tf->cause & ~((uintptr_t)1 << (__riscv_xlen - 1));
    const char *type;

    switch (cause)
    {
    // 时钟中断：
    //   1. clock_set_next_event() 预约下一次定时器事件，保证 ticks 持续产生；
    //   2. ++ticks 更新全局时钟计数（gettime_msec() 按 10ms/tick 换算）；
    //   3. sched_class_proc_tick(current) 把节拍交给当前调度类：
    //      RR/Stride/CFS 消耗时间片或更新虚拟时间，并按需置 need_resched；
    //      真正的上下文切换发生在 trap() 返回用户态前的 need_resched 检查处。
    // current 为 NULL 时（内核尚未创建进程）只更新时钟，不调用调度器。
    case IRQ_S_TIMER:
        clock_set_next_event();
        ++ticks;
        // The class accounts for time. The user return path checks need_resched.
        if (current != NULL)
        {
            sched_class_proc_tick(current);
        }
        return;
    case IRQ_U_SOFT:  type = "User software"; break;
    case IRQ_S_SOFT:  type = "Supervisor software"; break;
    case IRQ_H_SOFT:  type = "Hypervisor software"; break;
    case IRQ_M_SOFT:  type = "Machine software"; break;
    case IRQ_U_TIMER: type = "User timer"; break;
    case IRQ_H_TIMER: type = "Hypervisor timer"; break;
    case IRQ_M_TIMER: type = "Machine timer"; break;
    case IRQ_U_EXT:   type = "User external"; break;
    case IRQ_S_EXT:   type = "Supervisor external"; break;
    case IRQ_H_EXT:   type = "Hypervisor external"; break;
    case IRQ_M_EXT:   type = "Machine external"; break;
    case IRQ_COP:     type = "Coprocessor"; break;
    case IRQ_HOST:    type = "Host"; break;
    default:
        print_trapframe(tf);
        return;
    }
    cprintf("%s interrupt (cause=%lu)\n", type, (unsigned long)cause);
}

//lab5 function1 2412267 update exception_handler
void exception_handler(struct trapframe *tf)
{
    if (tf->cause == CAUSE_USER_ECALL && current != NULL && !trap_in_kernel(tf))
    {
        tf->epc += 4;
        syscall();
        return;
    }
    print_trapframe(tf);
    if (current != NULL && !trap_in_kernel(tf))
    {
        do_exit(-E_KILLED);
    }
    panic("unhandled exception in kernel");
}

static inline void trap_dispatch(struct trapframe *tf)
{
    if ((intptr_t)tf->cause < 0)
    {
        // interrupts
        interrupt_handler(tf);
    }
    else
    {
        // exceptions
        exception_handler(tf);
    }
}

/* *
 * trap - handles or dispatches an exception/interrupt. if and when trap() returns,
 * the code in kern/trap/trapentry.S restores the old CPU state saved in the
 * trapframe and then uses the iret instruction to return from the exception.
 * */
void trap(struct trapframe *tf)
{
    // dispatch based on what type of trap occurred
    //    cputs("some trap");
    if (current == NULL)
    {
        trap_dispatch(tf);
    }
    else
    {
        struct trapframe *otf = current->tf;
        current->tf = tf;

        bool in_kernel = trap_in_kernel(tf);

        trap_dispatch(tf);

        current->tf = otf;
        if (!in_kernel)
        {
            if (current->flags & PF_EXITING)
            {
                do_exit(-E_KILLED);
            }
            // Lab 6：need_resched 由调度类的 proc_tick（或 yield 等）置位，
            // 在返回用户态前统一检查并调度，避免在任意内核代码点发生切换。
            if (current->need_resched)
            {
                schedule();
            }
        }
    }
}
