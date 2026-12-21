#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <riscv.h>
#include <sbi.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);

// lab4: 2411520 - retain the kernel-only sscratch invariant.
void cpu_idle(void)
{
    for (;;)
        if (current->need_resched)
            schedule();
}

void proc_run(struct proc_struct *proc)
{
    if (proc == current)
        return;
    bool flag;
    struct proc_struct *prev = current;
    local_intr_save(flag);
    current = proc;
    write_csr(satp, ((uint64_t)SATP_MODE_SV39 << 60) | (proc->pgdir >> PGSHIFT));
    flush_tlb();
    switch_to(&prev->context, &proc->context);
    local_intr_restore(flag);
}

// lab5 function2 2412267 update alloc_proc
//lab6 function1-1 2414067 update alloc_proc
static struct proc_struct *alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(*proc));
    if (proc != NULL)
    {
        memset(proc, 0, sizeof(*proc));
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        proc->pgdir = boot_pgdir_pa;
        list_init(&proc->list_link);
        list_init(&proc->hash_link);

        // Lab 6：初始化调度相关字段，保证新进程在首次入队前处于确定的"未入队"状态。
        //   rq = NULL、run_link 为空链表 => 不在任何运行队列；
        //   time_slice = 0 => 入队时由调度类按 max_time_slice 初始化；
        //   lab6_run_pool 初始化为孤立节点 => 之后可安全插入斜堆；
        //   lab6_stride = 0、lab6_priority = 1 => Stride 的初始虚拟时间与默认权重；
        // 扩展字段 expected_ticks 与 vruntime 已由函数开头的 memset 清零。
        // A new process owns neither a queue slot nor a time slice until wakeup.
        proc->rq = NULL;
        list_init(&proc->run_link);
        proc->time_slice = 0;
        skew_heap_init(&proc->lab6_run_pool);
        proc->lab6_stride = 0;
        proc->lab6_priority = 1;
    }
    return proc;
}

// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    memcpy(proc->name, name, strnlen(name, PROC_NAME_LEN));
    return proc->name;
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}



// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}

// lab5 function2 2412267 update kernel_thread
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(tf));
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    tf.epc = (uintptr_t)kernel_thread_entry;
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE;
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}

// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

static int copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *old = current->mm, *mm;
    if (old == NULL)
        return 0;
    if (clone_flags & CLONE_VM)
        mm = old;
    else
    {
        if ((mm = mm_create()) == NULL)
            return -E_NO_MEM;
        if (setup_pgdir(mm) != 0)
        {
            mm_destroy(mm);
            return -E_NO_MEM;
        }
        lock_mm(old);
        int ret = dup_mmap(mm, old);
        unlock_mm(old);
        if (ret != 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
            return ret;
        }
    }
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;
}

static void copy_thread(struct proc_struct *proc, uintptr_t stack, struct trapframe *tf)
{
    proc->tf = (void *)(proc->kstack + KSTACKSIZE - sizeof(*tf));
    *proc->tf = *tf;
    proc->tf->gpr.a0 = 0;
    proc->tf->gpr.sp = stack ? stack : (uintptr_t)proc->tf;
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)proc->tf;
}

// lab5 function2 2412267
static int load_icode(unsigned char *binary, size_t size)
{
    if (size < sizeof(struct elfhdr))
        return -E_INVAL_ELF;
    struct elfhdr *elf = (void *)binary;
    if (elf->e_magic != ELF_MAGIC || elf->e_elf[0] != 2 || elf->e_elf[1] != 1 ||
        elf->e_machine != 243 || elf->e_type != 2 || elf->e_phentsize != sizeof(struct proghdr) ||
        elf->e_phoff > size || elf->e_phnum > (size - elf->e_phoff) / sizeof(struct proghdr))
        return -E_INVAL_ELF;
    struct mm_struct *mm = mm_create();
    if (mm == NULL)
        return -E_NO_MEM;
    int ret = setup_pgdir(mm);
    if (ret != 0)
    {
        mm_destroy(mm);
        return ret;
    }
    struct proghdr *ph = (void *)(binary + elf->e_phoff);
    for (size_t i = 0; i < elf->e_phnum; ++i)
    {
        struct proghdr *p = ph + i;
        if (p->p_type != ELF_PT_LOAD)
            continue;
        if (p->p_memsz == 0 && p->p_filesz == 0)
            continue;
        ret = -E_INVAL_ELF;
        if (p->p_filesz > p->p_memsz || p->p_offset > size || p->p_filesz > size - p->p_offset ||
            p->p_va < USERBASE || p->p_va >= USTACKTOP - USTACKSIZE ||
            p->p_memsz > USTACKTOP - USTACKSIZE - p->p_va)
            goto fail;
        uint32_t vm = 0, perm = PTE_U | PTE_A;
        if (p->p_flags & ELF_PF_R)
        {
            vm |= VM_READ;
            perm |= PTE_R;
        }
        if (p->p_flags & ELF_PF_W)
        {
            vm |= VM_WRITE | VM_READ;
            perm |= PTE_W | PTE_R | PTE_D;
        }
        if (p->p_flags & ELF_PF_X)
        {
            vm |= VM_EXEC;
            perm |= PTE_X;
        }
        if (!(perm & (PTE_R | PTE_X)))
            goto fail;
        if ((ret = mm_map(mm, p->p_va, p->p_memsz, vm, NULL)) != 0)
            goto fail;
        uintptr_t lo = ROUNDDOWN(p->p_va, PGSIZE), end = p->p_va + p->p_memsz;
        for (; lo < end; lo += PGSIZE)
        {
            struct Page *page = pgdir_alloc_page(mm->pgdir, lo, perm);
            if (page == NULL)
            {
                ret = -E_NO_MEM;
                goto fail;
            }
            memset(page2kva(page), 0, PGSIZE);
            uintptr_t begin = lo > p->p_va ? lo : p->p_va;
            uintptr_t file_end = p->p_va + p->p_filesz;
            uintptr_t stop = lo + PGSIZE < file_end ? lo + PGSIZE : file_end;
            if (begin < stop)
                memcpy((char *)page2kva(page) + (begin - lo),
                       binary + p->p_offset + (begin - p->p_va), stop - begin);
        }
    }
    struct vma_struct *entry = find_vma(mm, elf->e_entry);
    if (entry == NULL || !(entry->vm_flags & VM_EXEC))
    {
        ret = -E_INVAL_ELF;
        goto fail;
    }
    ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE, VM_READ | VM_WRITE | VM_STACK, NULL);
    if (ret != 0)
        goto fail;
    /* Eagerly back every usable stack page; leave the first page as a guard. */
    for (uintptr_t addr = USTACKTOP - USTACKSIZE + PGSIZE; addr < USTACKTOP; addr += PGSIZE)
    {
        struct Page *page =
            pgdir_alloc_page(mm->pgdir, addr, PTE_U | PTE_R | PTE_W | PTE_A | PTE_D);
        if (page == NULL)
        {
            ret = -E_NO_MEM;
            goto fail;
        }
        memset(page2kva(page), 0, PGSIZE);
    }
    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    write_csr(satp, ((uint64_t)SATP_MODE_SV39 << 60) | (current->pgdir >> PGSHIFT));
    flush_tlb();
    asm volatile("fence.i" ::: "memory");
    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(*tf));
    tf->gpr.sp = USTACKTOP;
    tf->epc = elf->e_entry;
    tf->status = (read_csr(sstatus) | SSTATUS_SPIE) & ~(SSTATUS_SPP | SSTATUS_SIE);
    return 0;
fail:
    exit_mmap(mm);
    put_pgdir(mm);
    mm_destroy(mm);
    return ret;
}

int do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    struct mm_struct *old = current->mm;
    if (size < sizeof(struct elfhdr) || size > KMEMSIZE ||
        !user_mem_check(old, (uintptr_t)binary, size, 0))
        return -E_INVAL;
    char saved_name[PROC_NAME_LEN + 1];
    size_t n = len < PROC_NAME_LEN ? len : PROC_NAME_LEN;
    if (!user_mem_check(old, (uintptr_t)name, n, 0))
        return -E_INVAL;
    memset(saved_name, 0, sizeof(saved_name));
    memcpy(saved_name, name, n);
    unsigned char *image = binary;
    if (old != NULL)
    {
        image = kmalloc(size);
        if (image == NULL)
            return -E_NO_MEM;
        memcpy(image, binary, size);
        write_csr(satp, ((uint64_t)SATP_MODE_SV39 << 60) | (boot_pgdir_pa >> PGSHIFT));
        flush_tlb();
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa;
        if (mm_count_dec(old) == 0)
        {
            exit_mmap(old);
            put_pgdir(old);
            mm_destroy(old);
        }
    }
    int ret = load_icode(image, size);
    if (image != binary)
        kfree(image);
    if (ret != 0)
        do_exit(ret);
    set_proc_name(current, saved_name);
    return ret;
}

int do_wait(int pid, int *code_store)
{
    if (code_store != NULL && !user_mem_check(current->mm, (uintptr_t)code_store, sizeof(int), 1))
        return -E_INVAL;
    for (;;)
    {
        bool intr_flag, has_child = 0;
        struct proc_struct *child = NULL;
        local_intr_save(intr_flag);
        if (pid > 0)
        {
            struct proc_struct *p = find_proc(pid);
            if (p != NULL && p->parent == current)
            {
                has_child = 1;
                if (p->state == PROC_ZOMBIE)
                    child = p;
            }
        }
        else if (pid == 0)
        {
            for (struct proc_struct *p = current->cptr; p != NULL; p = p->optr)
            {
                has_child = 1;
                if (p->state == PROC_ZOMBIE)
                {
                    child = p;
                    break;
                }
            }
        }
        if (child != NULL)
        {
            if (code_store != NULL &&
                !copy_to_user(current->mm, code_store, &child->exit_code, sizeof(int)))
            {
                local_intr_restore(intr_flag);
                return -E_INVAL;
            }
            unhash_proc(child);
            remove_links(child);
            put_kstack(child);
            kfree(child);
            local_intr_restore(intr_flag);
            return 0;
        }
        if (!has_child)
        {
            local_intr_restore(intr_flag);
            return -E_BAD_PROC;
        }
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        local_intr_restore(intr_flag);
        schedule();
        if (current->flags & PF_EXITING)
            do_exit(-E_KILLED);
    }
}

// lab5 function3 2412267
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    if (nr_process >= MAX_PROCESS)
        return -E_NO_FREE_PROC;
    struct proc_struct *proc = alloc_proc();
    if (proc == NULL)
        return -E_NO_MEM;
    proc->parent = current;
    int ret = setup_kstack(proc);
    if (ret != 0)
    {
        kfree(proc);
        return ret;
    }
    ret = copy_mm(clone_flags, proc);
    if (ret != 0)
    {
        put_kstack(proc);
        kfree(proc);
        return ret;
    }
    copy_thread(proc, stack, tf);
    bool flag;
    local_intr_save(flag);
    proc->pid = get_pid();
    hash_proc(proc);
    set_links(proc);
#ifdef SCHED_BENCH
    // 基准测试模式：从 initproc 创建的任务故意保持 PROC_SLEEPING 且不入队，
    // 由 run_case() 在设置权重与 SJF 估计值后按时钟节拍统一放行，从而精确控制到达时刻。
    // 其它情况（普通用户进程、init 线程本身）仍按常规立即唤醒入队。
    // The launcher sets estimates and releases workers at their arrival tick.
    if (current == initproc)
        proc->state = PROC_SLEEPING;
    else
#endif
        wakeup_proc(proc);
    local_intr_restore(flag);
    return proc->pid;
}

// lab5 function4 2412267
int do_exit(int error_code)
{
    if (current == idleproc || current == initproc)
        panic("idle/init cannot exit");
    struct mm_struct *mm = current->mm;
    if (mm != NULL)
    {
        write_csr(satp, ((uint64_t)SATP_MODE_SV39 << 60) | (boot_pgdir_pa >> PGSHIFT));
        flush_tlb();
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa;
        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
    }
    bool flag;
    local_intr_save(flag);
    current->state = PROC_ZOMBIE;
    current->exit_code = error_code;
    if (current->parent->wait_state == WT_CHILD)
        wakeup_proc(current->parent);
    while (current->cptr != NULL)
    {
        struct proc_struct *child = current->cptr;
        current->cptr = child->optr;
        if (current->cptr)
            current->cptr->yptr = NULL;
        child->parent = initproc;
        child->yptr = NULL;
        child->optr = initproc->cptr;
        if (child->optr)
            child->optr->yptr = child;
        initproc->cptr = child;
        if (child->state == PROC_ZOMBIE && initproc->wait_state == WT_CHILD)
            wakeup_proc(initproc);
    }
    local_intr_restore(flag);
    schedule();
    panic("zombie process returned");
}

int do_yield(void)
{
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid)
{
    bool flag;
    local_intr_save(flag);
    struct proc_struct *p = find_proc(pid);
    if (p == NULL || p == idleproc || p == initproc || p->state == PROC_ZOMBIE)
    {
        local_intr_restore(flag);
        return -E_INVAL;
    }
    int ret = -E_KILLED;
    if (!(p->flags & PF_EXITING))
    {
        p->flags |= PF_EXITING;
        if (p->wait_state & WT_INTERRUPTED)
            wakeup_proc(p);
        ret = 0;
    }
    local_intr_restore(flag);
    return ret;
}

#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)

// lab5 function2 2412267
static int kernel_execve(const char *name, unsigned char *binary, size_t size)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(tf));
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE;
    current->tf = &tf;
    int ret = do_execve(name, strlen(name), binary, size);
    if (ret == 0)
    {
        intr_disable();
        forkrets(&tf);
        panic("exec returned from user entry");
    }
    return ret;
}

static int user_main(void *arg)
{
#ifdef TEST
    KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    KERNEL_EXECVE(priority);
#endif
    panic("user_main exec failed");
}

static int init_main(void *arg)
{
    kmalloc_trim();
    size_t free_before = nr_free_pages(), heap_before = kallocated();
    // 基准测试模式：init 直接运行调度器基准测试，而不是启动 priority 用户程序。
#ifdef SCHED_BENCH
    sched_benchmark();
#else
    int pid = kernel_thread(user_main, NULL, 0);
    assert(pid > 0);
    while (do_wait(0, NULL) == 0)
        schedule();
#endif
    assert(current == initproc && current->cptr == NULL);
    assert(nr_process == 2);
    kmalloc_trim();
    cprintf("all user-mode processes have quit.\n");
    assert(nr_free_pages() == free_before && kallocated() == heap_before);
    cprintf("init check memory pass.\n");
    sbi_shutdown();
    for (;;)
        ;
}

void proc_init(void)
{
    list_init(&proc_list);
    for (size_t i = 0; i < HASH_LIST_SIZE; ++i)
        list_init(&hash_list[i]);
    idleproc = alloc_proc();
    assert(idleproc != NULL);
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    set_proc_name(idleproc, "idle");
    current = idleproc;
    nr_process++;
    int pid = kernel_thread(init_main, NULL, 0);
    assert(pid > 0);
    initproc = find_proc(pid);
    assert(initproc != NULL && initproc->pid == 1);
    set_proc_name(initproc, "init");
}

// Lab 6：设置当前进程的优先级（权重），由 sys_lab6_set_priority 系统调用进入。
// priority 为 0 时按最低权重 1 处理，避免 Stride/CFS 中出现除零或步长为 0。
// 打印 "set priority to N" 既便于观察 priority 程序的输出，也是 grade.sh 检查的文本。
// For lab6, set the process's priority (bigger value will get more CPU time)
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    if (priority == 0)
        current->lab6_priority = 1;
    else
        current->lab6_priority = priority;
}
