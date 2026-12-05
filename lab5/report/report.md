# Lab5 用户程序 实验报告

## 实验基本信息

| 项目 | 内容 |
|---|---|
| 实验 | RISC-V uCore Lab5：用户程序 |
| 日期 | 2026-12-05 |
| 小组成员学号 | 2411520、2412267、2414067 |
| 本次实现 | 四个必做模块、COW 扩展及双重 GDB 调试；Lab2～4 功能按已有代码迁移 |
| 原始材料 | 用户提供的 lab5.zip，内部目录为 lab5_new |
| 目录 | ../code 为源码，本目录为报告和验证证据 |

本次按指导书四个必做模块组织实现。代码中的 lab5 注释保留，并将 YOUR CODE 替换为本次实现者学号。历史模块继续保留原分工来源，不将本次工作描述成其他组员已完成的工作。

本报告按仓库既有模板组织：实验目的、环境、整体逻辑、逐模块实现及规格/提示词、测试、思考题、扩展、原理对应和未覆盖内容。四个必做模块已完成，默认 fork 已采用 COW；原评分与独立 COW 测试分开运行。用户已明确授权新增 COW 独立测试，原评分注入器和原用户用例保留。双重 GDB 的详细方法、真实观察与环境边界见第八节。

### 小组分工

| 成员 | 模块复核与答辩责任 | 报告责任 |
|---|---|---|
| 2414067 窦思微 | A：系统调用 ABI、双栈 Trap、ELF 装载和首次 U 态进入 | 第三节、第四节模块一/二及 ELF 思考题复核 |
| 2412267 高家铭 | B：fork、COW、exit/wait/yield/kill 与资源回收 | 第四节模块三/四、COW 设计与状态机 |
| 2411520 谢国辉 | C：原评分完整性、独立测试、双 GDB、运行证据 | 环境、测试、调试记录、总结及配图整理 |

以上是本次交付的模块责任安排，不能据此推断每位成员已独立完成这些操作。本次会话的实现与验证由 Codex 统一辅助；已有代码作者注释保留，新增必做模块仍标记 2412267，不将历史作者改成复核负责人。完整交接清单见 [分工文档](../分工.md)。

## 一、实验目的

Lab4 能创建并切换内核线程，但它们共享内核地址空间，始终在 S 模式运行。Lab5 要建立受权限隔离的用户进程，让程序在 U 模式执行，通过 ecall 请求内核服务，再用 sret 返回。

实验具体完成：系统调用分发；ELF 用户程序装载；fork 时复制地址空间与执行现场；exit、wait、yield、kill 共同组成的进程生命周期；支持用户栈和内核栈切换的异常返回。

## 二、实验环境与文件完整性

本机 WSL Ubuntu 无法启动，错误涉及 Hyper-V 虚拟化服务；原有 SSH 开发主机也不可达。因此本次在已有 MSYS2 环境中安装并使用原生 Windows RISC-V 工具链和 QEMU，没有修改系统虚拟化配置。

| 工具 | 实际环境 |
|---|---|
| 宿主 | Windows，MSYS2 UCRT64/MSYS shell |
| 编译器 | riscv64-unknown-elf GCC 15.1.0 |
| 模拟器 | QEMU 10.1.0，virt 机器，默认 OpenSBI 1.5.1 |
| CPU/ABI | rv64imac_zicsr_zifencei / lp64 |
| 内存与时钟 | 默认 128 MiB；DTB 解析；10 MHz 时间基准，100 Hz 定时事件 |
| AI 编程工具 | Codex 桌面应用，GPT-6 系列代理；会话未提供各成员分别使用其他模型的记录 |
| 源码调试环境 | 原 WSL 磁盘的独立写入快照，经 x86 QEMU TCG 运行 Linux；复用 Lab2/3 的 QEMU 6.2.0 调试构建和 GDB |
| 调试编译器 | 快照中 riscv64-unknown-elf GCC 10.2，使用 RISCV_ARCH=rv64imac |
| 评分来源 | 压缩包原有 tools/test_lab5.c、test_lab5.h、inject.py、grade.sh |

原包含系统调用框架、15 个用户程序、测试和注入脚本。补充的 COW 测试位于独立路径，不进入原评分注入流程。完整性记录见 [original-tests-integrity.json](evidence/original-tests-integrity.json)：两份 test_lab5 文件、inject.py 及原有用户测试程序均与压缩包一致。修改的 user/libs 是正式用户库，不是测试用例。

原评分脚本使用 GDB 断点控制 QEMU。在当前环境下，通过 GRADE_BRKFUN 为空选择无 GDB 模式，取消 -S，并等待 QEMU 实际退出，超过原有超时上限即失败。脚本中的检查字符串、禁止输出和分值不变；另将旧的 loader 启动方式适配为 -kernel。这里保留的是原评分逻辑，不将结果称作课程线上平台评分。

## 三、实验整体逻辑分析

### 3.1 从内核线程到用户程序

可以把这一章看成一条启动链和一条服务链。启动链负责让 CPU 第一次进入用户态；服务链负责用户程序之后怎样进入内核并返回。

```text
kern_init → proc_init → idleproc
                         ↓ kernel_thread
                     initproc / init_main
                         ↓ 创建并等待
                     user_main 内核线程
                         ↓ kernel_execve / do_execve
                load_icode 建立私有用户地址空间
                         ↓ forkrets → __trapret → sret
                  用户 ELF 的 _start → umain → main
```

新进程装载成功，不等于已经切到 U 模式。load_icode 负责准备页表、代码和返回状态；kernel_execve 将控制流接到 forkrets 和 __trapret，sret 才真正完成首次进入用户态。

```text
用户库准备 a0～a5 → ecall
       ↓
硬件记录 sepc/scause，进入 stvec 指定入口
       ↓
SAVE_ALL 换到内核栈，建立 trapframe
       ↓
trap → exception_handler → syscall → sys_* → do_*
       ↓
结果写回 frame.a0；处理退出意图和重调度
       ↓
RESTORE_ALL → sret → 用户程序继续
```

### 3.2 为什么按这个顺序实现

先接回物理页分配、映射和线程切换，确保最基础的资源可靠。随后实现用户栈/内核栈双向 Trap 返回与系统调用分发，再装载第一个用户程序。之后完善 fork 复制及父子关系，最后用 exit/wait/kill 闭合资源回收，避免仅仅能打印 hello、却无法结束进程的半成品。

## 四、实验内容与实现

### 4.1 前置模块与运行基础

Lab5 原包在 Lab2～4 的位置保留空白。default_pmm.c 迁移已有 best-fit 分配与地址有序合并，保留原包的 basic_check、default_check；pmm.c 迁移 page_init、page_insert、page_remove；sched.c 与 switch.S 接回已有选择和上下文保存恢复。

本次默认管理器对外名称保留 default_pmm_manager，以匹配原包接口和评分输出；分配策略实际为继承的 best-fit。该名称不应被解释为改成了 first-fit。

原始启动页表仅有高地址映射。开启 satp 后、跳转到高地址之前，CPU 仍需在低地址取指，因此补上短暂的低地址恒等映射。进入 pmm_init 后创建新的 4 KiB 内核映射页表，切换到它，再开始后续用户页表管理。用户进程继承内核部分的高地址映射，用户部分则使用各自私有表页。

所有中间级 PTE 只设置 V，不带 U/A/D/R/W/X；用户可访问属性和读写执行权限放在叶子项。原始 check_pgdir 对根非叶项 U 的断言与规范冲突，本次沿用 Lab4 已验证的修正，改为确认中间表有效。没有删除这一检查，也没有改动独立的 test_lab5 或用户用例。

### 4.2 模块一：用户态系统调用

负责人：2412267。主要文件为 [syscall.c](../code/kern/syscall/syscall.c)、[trap.c](../code/kern/trap/trap.c)、[trapentry.S](../code/kern/trap/trapentry.S) 和 [用户系统调用库](../code/user/libs/syscall.c)。

系统调用号在 a0，五个参数在 a1～a5；返回值写回 a0。exception_handler 识别 CAUSE_USER_ECALL，将 epc 加 4 后调用 syscall，避免返回后重复执行 ecall。

syscall 从 current->tf 取值，先验证编号范围和函数指针是否存在，再调用分发表。编号无效或未实现时返回 -E_INVAL，和原测试一致。sys_exit/fork/wait/exec/yield/kill/getpid/putc/pgdir 分别转换参数并调用内核层接口，不在分发器里混入进程创建和页面回收。

涉及指针的 wait 和 exec 参数由对应 do_* 路径验证。user_mem_check 同时检查地址区间、VMA 权限和实际用户 PTE，处理长度溢出、跨页访问与栈保护页，避免仅仅“属于 VMA”却实际没有映射时触发内核异常。

#### 双栈返回

SAVE_ALL 使用 sscratch 区分来源：在用户态时 sscratch 保存内核栈顶，进入 Trap 后交换 sp/sscratch；在内核态时 sscratch 为零，继续使用当前内核栈。保存后将 sscratch 清零，使嵌套内核异常仍能使用内核路径。

RESTORE_ALL 从 frame.status 判断 SPP。返回用户态时，将 frame 上方恢复后的内核栈顶写入 sscratch，为下一次用户 Trap 留好入口；返回内核态时保持 sscratch=0。之后恢复 CSR 和通用寄存器，sp 最后恢复。

```text
从 U 进入：用户 sp → frame.gpr.sp；内核栈承载 frame
返回 U：frame 结束位置 → sscratch；frame.gpr.sp → 用户 sp
返回 S：sscratch=0；frame.gpr.sp → 原内核 sp
```

#### 规格与最终提示词

本次要求被整理成以下可复用的最终规格，重点是约定与边界，不以人工修改测试代替实现。

```text
[任务] 在给定 syscall.c、trap.c、trapentry.S 内实现用户 ecall 闭环。
[依赖] 使用现有 unistd.h 编号，a0 编号，a1～a5 参数，a0 返回值。
[要求] ecall 的 epc 前移 4；非法编号返回 -E_INVAL；保持 RV64 宽度；
       双栈返回遵守 sscratch 的 U/S 不变量；sp 最后恢复。
[边界] 用户指针由具体操作验证；U 态非法访问结束进程；S 态未知异常报警。
[验收] 原 test_lab5 的 syscall 断言以及用户 hello、faultread 等用例通过。
```

实现中发现原用户库有两个问题：无论实际参数有多少都从可变参数列表读五项，以及用 sd 将 8 字节结果写进 4 字节 int。最终改成固定宽度的寄存器操作数，并补全现有头文件和用户库中的 exec 接口，这一用户库修正不修改原测试用例。

### 4.3 模块二：创建并加载第一个用户进程

负责人：2412267。主要实现位于 [proc.c](../code/kern/process/proc.c)。

alloc_proc 分配 PCB 后清零全部字段，设置 UNINIT、pid=-1、共享内核根页表，并初始化两个链表节点。新增的退出码、等待状态和子女兄弟指针不再保留未初始化值。

kernel_thread 构造初始 frame：s0 保存函数，s1 保存参数，epc 指向 kernel_thread_entry，SPP/SPIE 等状态用于安全返回 S 模式。init_main 创建 user_main，然后反复等待所有子进程及收养进程退出。

user_main 根据 TEST 选择原包内嵌 ELF，默认选择 hello。kernel_execve 准备一份可供恢复的 frame，调用 do_execve，成功后关闭本地中断并转入 forkrets；不会只打印成功后继续留在原内核调用栈。

#### load_icode 装载过程

1. 检查 ELF64 魔数、RISC-V 机器类型、程序头尺寸和边界，避免文件偏移越界。
2. 创建 mm 和私有根页表，复制共享内核高地址部分。
3. 对每个 PT_LOAD 检查 filesz≤memsz、用户地址范围与栈区冲突，建立 VMA。
4. 分配数据页并清零，拷贝文件内容；未被文件覆盖的部分保持零，实现 BSS 语义。
5. 根据 ELF 标志建立 U/R/W/X 叶权限；可写页同时可读，设置当前平台需要的 A/D 状态。
6. 创建 1 MiB 用户栈 VMA，预分配除底部保护页外的页面。
7. 检查入口落在可执行 VMA，安装新的 satp，刷新 TLB 和指令缓存。
8. 清理并填写 frame：sp=USTACKTOP，epc=ELF 入口，SPP=0、SPIE=1，准备 sret 返回 U 模式。

这里采用预分配，不是按需分页。本章遇到未映射用户页时终止进程，没有宣称已经实现通用缺页恢复或页面换出。

#### exec 与 wait

do_execve 先验证名字和二进制区间。旧 mm 存在时，先把二进制复制到内核缓冲区，再切换回内核根页表并释放旧 mm，防止一边销毁旧用户映像、一边继续从它读取装载内容。完成新程序装载后更新进程名称；装载失败进入退出路径。

do_wait 验证退出码存储指针，按 PID 或任意子进程条件扫描。找到僵尸时提取退出码，移出哈希表和父子链，释放内核栈和 PCB；有子进程但未退出就设 SLEEPING/WT_CHILD 并调度；没有符合条件的子进程返回 -E_BAD_PROC。检查、设置等待状态的关键区受本地中断保护，以免丢失唤醒。

```text
[任务] 把 user_main 内核线程转换为真正用户进程，并由 init 等待回收。
[要求] ELF 边界检查；BSS 清零；用户栈和保护页；正确的 U 模式 frame；
       kernel_execve 必须进入恢复出口；wait 区分无子进程、等待、僵尸回收。
[失败] 按资源取得顺序逆序清理，不能释放当前仍在执行的内核栈。
[验收] hello、testbss、badarg、exit 和退出后内存检查通过。
```

### 4.4 模块三：复制用户进程

负责人：2412267。涉及 [proc.c](../code/kern/process/proc.c)、[vmm.c](../code/kern/mm/vmm.c)、[pmm.c](../code/kern/mm/pmm.c)。

do_fork 依次分配 PCB、独立内核栈，处理地址空间，复制 trapframe 和 context，再分配 PID、加入哈希表与父子链，最后置 RUNNABLE。失败路径回收已经取得的资源；尚未准备好的线程不会先暴露给调度器。

copy_thread 将 child frame 放在子线程自己的内核栈上，设置其 a0=0。父进程的系统调用返回值则是 do_fork 返回的子 PID，因此形成“父得 PID，子得 0”的两条执行流。

copy_mm 在父 mm 为 NULL 时走内核线程路径；CLONE_VM 时共享并增加 mm 引用；普通 fork 时创建新 mm 和页表，并在父 mm 锁保护下调用 dup_mmap。

dup_mmap 按 VMA 顺序复制区间和权限，copy_range 再按页处理映射。默认普通 fork 复制 VMA 和私有页表，暂时共享数据物理页。原来可写或已经标记 COW 的页撤销父子 PTE_W、设置 PTE_COW；真正只读页保持只读且不设置 COW。写入时才复制，详见第八节。保留 LAB5_EAGER_COPY 编译开关作为立即复制参考路径，默认不启用。

```text
fork 后：父虚拟页 A ─┐
                    ├→ 同一物理页 P，父子均只读且带 COW 标记
        子虚拟页 A ─┘
子写入时：分配 Q，复制 P → Q，再让子 A → Q、可写；父仍 A → P。
```

复制中途失败时，调用者释放已建立的用户映射和空表页，再释放根和 mm。exit_range 已修正为：检查所有表项确实为空才回收上层表，不能因为局部区间清空，就释放仍承载其他 VMA 的表页。

```text
[任务] 实现 do_fork、copy_mm、dup_mmap、copy_range。
[依赖] 复用页映射和引用计数、PCB、context、trapframe 及父子链接口。
[要求] 普通 fork 用 COW 保证逻辑独立；CLONE_VM 共享整个 mm 并维护计数；
       父返回 PID，子 frame.a0=0；只登记资源齐全的子进程。
[失败] 未复制完的映射、表页、根、栈、PCB 均应有清理路径。
[验收] 原 forktest，另跑原包 forktree，检查退出后页数和内核对象计数。
```

### 4.5 模块四：退出、让出与终止

负责人：2412267。主要文件为 [proc.c](../code/kern/process/proc.c) 与 [sched.c](../code/kern/schedule/sched.c)。

do_exit 禁止 idle/init 自行退出。普通进程先切回内核页表，减少 mm 引用，最后一个引用释放用户页、表页、根和 VMA；随后设 ZOMBIE 并记录 exit_code。父进程若正在 WT_CHILD 等待，则唤醒。未退出的子女和已经变成僵尸的子女都重新交给 init；init 需要回收时也会被唤醒。

当前正在使用的内核栈不能在 do_exit 中释放。退出后调用 schedule，僵尸不再进入正常执行；内核栈和 PCB 由父进程的 do_wait 回收。

do_yield 只设置 need_resched，返回用户态前的 trap 路径执行调度。do_kill 查找目标，拒绝非法或受保护的对象，设置 PF_EXITING；若目标在可中断等待中，则唤醒。目标在返回用户态的安全点观察退出标志并进入 do_exit。

时钟仍每 10ms 重设下一事件并计数；每 100 tick 请求一次重新调度，形成约 1 秒的简单时间片。主动 yield 和 wait 不需要等到时间片到期。纯计算的 spin 子进程也可被时钟抢占，因此父进程可以重新获得 CPU 并执行 kill。

```text
UNINIT → RUNNABLE → SLEEPING → RUNNABLE
              ↓ exit                  ↑ 唤醒
            ZOMBIE → 父进程 wait → 回收
```

```text
[任务] 实现 exit、yield、kill，并与 wait 和调度闭合。
[要求] idle/init 保护；mm 最后引用才释放；退出进程不释放自己的活动栈；
       僵尸由父回收；孤儿交给 init；kill 唤醒可中断等待；用户返回点处理退出标志。
[验收] 原 exit、spin、forktest；额外运行原包 waitkill 和 forktree。
```

### 4.6 堆分配器与回收检查

多进程测试暴露了原 SLOB 只合并空闲块、不归还完全空闲物理页的问题。增加 kmalloc_trim，在进程被 wait 回收的边界扫描空闲块，将完整空页归还物理分配器，保留不满页的首尾块；不在 SLOB 刚扩容时立即回收，以免形成申请与释放循环。

同时将原来恒返回 0 的堆计数改成实际在用分配量，按分配块记账；init 前后同时检查物理空闲页数和在用堆分配量。大块申请的页阶也改为向上取整，防止非二次幂大小的 exec 缓冲区取得不足空间。

这些修改解决真实资源管理问题，没有取消原来的内存检查。它们不意味着已经实现通用多核并发堆分配；当前仍依赖单核环境和本地中断保护。

## 五、实现迭代与问题定位

| 问题 | 证据或发现方式 | 处理与原因 |
|---|---|---|
| WSL 无法启动 | 工具报告虚拟化服务不可用 | 改用现有 MSYS2 和原生工具链，未修改系统设置 |
| GCC 15 拒绝整数到指针的隐式转换 | 首轮编译 kmalloc.c 错误 | kva2page 调用显式转换为 void* |
| OpenSBI 后没有内核输出 | [first-boot.log](evidence/first-boot.log) 超时 | 在切换高地址前保留恒等映射，修正开启分页时取指路径 |
| 非叶 U 位与新 QEMU 冲突 | 源码检查及 Lab4 已有适配记录 | 中间项只设置 V，用户权限留在叶项 |
| 用户系统调用返回值可能覆盖栈 | 原包 sd 写入 int 的源码审查 | 固定 RV64 寄存器操作数，避免 8 字节写入 4 字节对象 |
| divzero 输出 0 而期望 -1 | [首轮评分日志](evidence/grade-first-failures.log) 与反汇编 | 1/zero 是 C 未定义行为，GCC -O2 未生成 DIV；仅该原始测试编译单元用 -O0，保留真实 DIV，不改测试源码和期望 |
| 父子输出交错导致字符串检查失败 | 首轮 exit 日志出现被打断的行 | 从每 tick 调度改为明确的 100 tick 时间片；单字符输出本身不承诺整行原子性，仍不应据此推断完整控制台锁 |
| forktest 最后内存不一致 | 首轮达到 forktest pass 后，内存断言失败 | 增加空闲 SLOB 页归还与真实堆计数，保持物理页和对象资源回收闭合 |
| 退出局部 VMA 可能误释放共享上层表 | exit_range 代码审查 | 每级确认整表已空再回收，多个 VMA 可安全共用上层表 |
| 无跨架构 GDB 时 -S 会一直停机 | 首次评分环境检查 | 增加明确无 GDB 启动分支，真实等待 QEMU 退出并保留超时失败，评分条件不变 |

testbss 故意写出数组边界，编译器给出的数组越界警告属于原用例设计，未通过删除语句或关闭整类警告规避。

## 六、测试与验证

### 6.1 原包评分

完整执行原包 13 个程序：badsegment、divzero、softint、faultread、faultreadkernel、hello、testbss、pgdir、yield、badarg、exit、spin、forktest。

每项保留原有用户程序输出检查，以及 Process Create、Syscall、Process Control 三组注入断言。最终结果为 **130/130**，见 [lab5-grade.log](evidence/lab5-grade.log)，早期必做版本的逐程序日志保存在 [evidence/grade](evidence/grade/)，最终 COW 版本的完整复跑结果以总日志为准。

![原包评分日志摘录](images/grade-result.png)

配图由本次保存的原始日志直接排版生成，用于阅读核对，原始文本仍保留。

测试程序必须真实进入 QEMU 执行。无 GDB 模式会检查模拟器退出和超时；既没有伪造 PASS 输出，也没有通过修改预期字符串让评分通过。

#### 评分适配的合理性与有效性

| 改动位置 | 原流程与当前环境的问题 | 最终处理 | 对评分语义的影响 |
|---|---|---|---|
| grade.sh 的 qemuopts | loader 仅把镜像写入指定地址，本次现代 virt/OpenSBI 启动链使用 kernel 参数 | 改为 -kernel bin/ucore.img，与普通启动保持一致 | 不改变输入程序、内核断言或输出期望 |
| brkfun 配置 | 默认强制 readline 断点；本机原生 GDB 无 RISC-V 目标，-S 会一直暂停 | GRADE_BRKFUN 为空时不暂停；未设置时保留原 readline 默认 | 提供明确的无 GDB 运行方式 |
| 无 GDB 的收尾 | 原有空分支没有等待完成，可能过早读日志 | 有界等待进程退出，超时失败，wait 检查退出码 | 避免将未执行完或异常结束的结果作为通过 |
| divzero 编译 | 原 C 表达式除零属于未定义行为，GCC 15 的 -O2 未生成所需 DIV | 仅该单元 -O0，测试源文件不变 | 测到原题期望的 RISC-V 整数除零行为，非定义 C 除零语义 |

原 test_lab5.c/test_lab5.h/inject.py 的哈希一致，15 个原用户程序也逐字节一致；check_regexps、禁止匹配项、测试顺序和每项分值保留。独立 COW 测试没有添加到原总分中，130 分仍来自原测试集合。可从 [相对原包的完整差异](evidence/changes-from-package.diff) 核对修改范围，从 [变更及新增文件清单](evidence/source-changes.json) 核对来源。

有效性还需要运行证据支持：最终 COW 源码重新执行了全部 13 个评分程序，得到 130/130；默认启动、额外原用例、COW 独立测试和双 GDB 分别提供退出、隔离、资源回收及特权切换证据。它们说明本地验证条件得到满足，不能据此保证课程平台的不同编译器和模拟器环境一定表现相同。

### 6.2 普通启动和额外原用例

普通 hello 启动实际输出用户进程 PID、hello pass、所有用户进程退出、init 内存检查通过，QEMU 以状态 0 正常结束，见 [lab5-qemu.log](evidence/lab5-qemu.log)。

![用户程序运行日志摘录](images/user-run.png)

另外保留了 QEMU 的 [中断/异常跟踪日志](evidence/qemu-interrupt-trace.log)，可观察真实 user_ecall 事件。它来自模拟器运行跟踪，不作为双重 GDB 已完成的证据。

原包还有两个未纳入 grade 的用例，本次单独运行：

- forktree：创建多层父子树，检查父进程先退出后，后代被 init 收养并全部回收。
- waitkill：父进程睡眠等待时被终止，其他子进程继续结束并正确回收。

分别见 [forktree-qemu.log](evidence/forktree-qemu.log)、[waitkill-qemu.log](evidence/waitkill-qemu.log) 和 [additional-cases.json](evidence/additional-cases.json)。这些文件来自执行原包已有程序，没有新写测试源文件。

### 6.3 复现命令

Linux 且具有对应工具链时，可在 code/ 运行：

```bash
make -j4
make qemu
GRADE_BRKFUN= make grade
```

GRADE_BRKFUN 为空表示使用受超时保护的无 GDB 模式。在具有 RISC-V GDB 的环境也可使用默认断点路径；需要以实际安装的 GDB 名称传入 GDB 变量。

切换单个用户程序：

```bash
make build-forktree
make qemu
make build-waitkill
make qemu
make touch
make
```

最后的 touch 加 make 会重新编译选择默认 hello 的 proc.c。单独执行 make qemu 不会自动抹掉上次 build-* 形成的程序选择。

### 6.4 验证的实际边界

原评分覆盖正常装载、系统调用、用户非法访问、BSS、fork、wait、yield 和 kill，不等于对所有失败注入和任意 ELF 都做过验证。用户态主动 exec 替换接口已经补全，但原包没有专门的再次 exec 用例，本次没有自行补写用例，因此不将该路径称为已被独立测试覆盖。

页表和资源复制中仍采用教学级实现，未实现多核 TLB shootdown、抢占内核或通用按需分页。控制台按字符提供服务，整行输出没有跨进程原子性保证。

### 6.5 最终验收清单

| 验收项 | 最终结果 | 证据 |
|---|---|---|
| 原评分：13 个程序与三组注入断言 | 130/130 | lab5-grade.log |
| COW：内核结构、模拟错误与 OOM | 全部通过 | cow/qemu.log |
| COW：真实用户故障与跨页回写 | 全部通过；QEMU 退出 0 | cow/summary.json |
| forktree、waitkill、默认 hello | 正常结束并通过资源检查 | 对应 qemu.log |
| 双重 GDB | 客体、宿主、同次 QEMU 均通过 | dual-gdb/ |
| 原测试完整性 | 原件逐字节相同 | original-tests-integrity.json |

## 七、指导书思考题：用户程序何时预先加载

Makefile 先把 user/ 中的程序与用户库编译为 ELF，再在链接内核时把这些 ELF 当作 binary 输入，形成 _binary_obj___user_*_out_start 和 size 符号。QEMU/OpenSBI 装入内核镜像时，这些 ELF 原始字节就已经随内核一起进入物理内存，早于 user_main 和 load_icode。

但“ELF 字节已经在内存”与“用户进程地址空间已经建立”是两件事。user_main 选定二进制，load_icode 才分配用户页、复制段内容、清零 BSS、设置用户栈和权限，然后 sret 才执行用户入口。

常见操作系统从文件系统查找可执行文件，读取 ELF，可能结合按需分页、动态链接和共享库。Lab5 尚无完整文件系统装载链，将程序内嵌能减少磁盘、路径查找等依赖，让本章专注权限切换、系统调用和进程生命周期。代价是程序集合与内核构建绑定，增加或更新程序通常需要重新链接镜像。

## 八、COW 扩展与双重 GDB 调试

### 8.1 COW 的目标与代码结构

COW（Copy on Write，写时复制）改变的是物理页复制的时机，不改变普通 fork 的隔离语义。刚 fork 时父子可以读同一物理页；任一方写入前，必须获得自己的可写页。父子仍有不同的 mm 和私有页表，不能把共享数据物理页与 CLONE_VM 共享整个地址空间混为一谈。

| 文件 | 核心对象或函数 | 职责 |
|---|---|---|
| [mmu.h](../code/kern/mm/mmu.h) | PTE_COW=0x100 | 使用 PTE 的 RSW 软件保留位，区分暂时只读与真正只读 |
| [pmm.c](../code/kern/mm/pmm.c) | copy_range、page_insert、page_remove_pte | fork 共享、撤写权限、映射引用计数及回收 |
| [vmm.c](../code/kern/mm/vmm.c) | cow_resolve_write、user_mem_check、copy_to_user | COW 修复、权限验证与内核回写 |
| [trap.c](../code/kern/trap/trap.c) | exception_handler | 用户 store page fault 接入 COW |
| [proc.c](../code/kern/process/proc.c) | do_wait、do_exit、init_main | 退出码安全回写、共享资源释放与最终检查 |
| [cowcheck.c](../code/kern/cowcheck/cowcheck.c) | cow_selftest | 内核状态断言、OOM 和受控错误模拟 |
| [cowtest.c](../code/user/cowtest.c) | main | 真实 U 态写故障、嵌套 fork、跨页回写与只读保护 |
| [grade_cow.py](../code/tools/grade_cow.py) | main | 独立构建、运行超时、退出状态与结果记录 |

实现维持四个不变量：真正只读页不能因 fault 获得写权限；带 COW 标记的 PTE 不能保留 W；Page.ref 随映射建立和撤销同步变化；修改 PTE 权限后必须失效 TLB，防止 CPU 继续使用旧的可写权限。

### 8.2 页面状态机

![COW 页面状态转换](images/cow-state.png)

可编辑图源：[cow-state.dot](images/cow-state.dot)。该图描述当前私有页 fork 路径，不扩展到文件映射或多核协议。

| 状态 | VMA 逻辑权限 | PTE 标志 | 引用数 | 写入时的动作 |
|---|---|---|---|---|
| 独占可写 | VM_WRITE | W=1、COW=0 | 通常 1 | 直接写 |
| 共享 COW | VM_WRITE | W=0、COW=1 | 大于 1 | 新分配、复制、替换写入方映射 |
| 独占 COW | VM_WRITE | W=0、COW=1 | 等于 1 | 原页加 W、清 COW，无需复制 |
| 真正只读 | 不允许写 | W=0、COW=0 | 一个或多个 | 拒绝写入 |
| 无映射 | 不满足访问要求 | V=0 或无表项 | 不适用 | 不作为 COW 修复 |
| 最后映射撤销 | 区域被释放 | PTE 清零 | 变为 0 | 回收物理页 |

只读是硬件当下看到的权限，COW 是内核记录的原因。若仅凭 W=0 就允许复制后写入，代码和只读数据也会被错误提升为可写。VMA 的 VM_WRITE 表示逻辑写权限，PTE_W 表示当前硬件直接写权限；COW 正是两者暂时不同的合法情况。

ref=1 时原地升级同样必要。例如子进程退出后，父页还标记 COW，但已不共享；此时复制并不增加隔离效果，只会浪费一页及一次复制。

### 8.3 fork 如何建立共享关系

copy_mm 为普通 fork 创建新 mm 与根页表；dup_mmap 复制 VMA；copy_range 按页共享物理页。如果源项有 W 或已有 COW，就构造 W=0、COW=1；真正只读项不添加 COW。

先用 page_insert 建立子映射并增加引用，成功后才降低父权限并刷新 TLB。如果该页的子表分配失败，父项保持原样。先前已处理的父页可能保留 ref=1 的 COW 状态，但失败子进程的资源会被清理，父进程下次写入可原地升级，不会产生悬空引用。

嵌套 fork 必须识别已有 COW 标记，不能因源项没有 W 就把它当成真正只读。CLONE_VM 则直接共享 mm；mm_count 是地址空间的持有者数，Page.ref 是数据页的映射引用数，二者不能互相替代。

### 8.4 写异常如何修复，为什么不能增加 epc

用户向 W=0 的 COW 页执行 store，触发 cause=15 的 store page fault，stval 给出故障虚拟地址。exception_handler 仅为用户态这一类故障尝试 COW；未知内核写故障仍保留诊断。

cow_resolve_write 验证用户地址、VMA 的 VM_WRITE、栈保护页以及 PTE 的 V/U/R/COW。共享时先申请新页、复制 4096 字节，再通过 page_insert 替换写入方映射；独占时直接加 W、清 COW。分配失败返回 -E_NO_MEM，旧 PTE、引用计数和内容保持不变。

成功后保持 epc 不变，让 CPU 重试刚才尚未完成的 store。系统调用则必须 epc+=4，因为服务已经由内核完成。前者若加 4 会漏写，后者若不加 4 会重复调用；两条异常路径的差别来自语义，而不是是否都经过 trap。

### 8.5 内核回写为什么也需要 COW

只拦截用户 store fault 不够。wait 向用户提供的地址写退出码，而这个地址可能仍处于 COW。内核能经高地址直接映射访问物理页，绕过用户 PTE 的 W 权限，因此直接写指针可能污染其他进程。

do_wait 已改用 copy_to_user。该函数先检查整个区间，再逐页执行：解决当前页 COW，重新读取最终 PTE，取得最终物理页的内核别名，复制该页可容纳的字节，再处理下一页。不能先保存旧物理页指针、分离映射后仍沿旧指针写入。

即使只有四字节退出码，也可能从页内偏移 4094 开始而跨页。独立测试构造这个地址，检查两页处理后仍得到 0x12345678。这里不承诺任意长 copyout 在后续页 OOM 时具有事务原子性：前面的片段可能已经写入；wait 回写失败时保留僵尸，允许后续处理。

### 8.6 独立测试及真实运行结果

用户明确授权后才加入独立测试。make grade-cow 启用 LAB5_COW_TEST 并运行 cowtest；原 make grade 不启用该宏，也不注入这些自测。危险的别名写入模拟只存在于独立测试构建。

内核测试直接核对 PPN、PTE 权限和 Page.ref：fork 共享同一物理页、嵌套 fork 计数正确、只读项无 COW、共享写分离、独占写原地升级。测试布局下 fork 分配 3 个表页而未复制数据页，证明延迟复制，不能误称为完全不分配页面。

OOM 测试申请真实 PMM 空闲页，放入 Page 链表直到分配失败；此时要求 COW 返回 -E_NO_MEM，且旧映射、ref 和字节不变。归还暂存页后重试必须成功。最后释放全部地址空间与表页，比较物理空闲页和在用堆分配量。

用户测试真实运行于 U 态，覆盖嵌套 fork 的不同写值、父方写入路径、wait 回写、跨页回写和真正只读页写入。非法写入子进程被终止，父进程内容不变。结构测试证明实际共享和延迟复制，行为测试证明故障处理后的隔离，两类证据不能互相代替。

```text
COW KERNEL SELFTESTS PASSED
COW user nested writes isolated.
COW wait copyout passed.
COW parent-first write isolated.
COW cross-page kernel copyout passed.
COW genuine read-only write rejected.
COW USER TESTS PASSED
COW runtime: shared=1572 copied=8 exclusive=10 user_faults=11 kernel_writes=7
init check memory pass.
```

计数在启动用户测试前清零，排除了内核自测影响。shared 统计共享映射事件，copied 为整页复制次数，exclusive 为原地升级次数，user_faults 为成功处理的用户写故障，kernel_writes 为逐页回写片段数；它们不是性能指标，也无需彼此相等。

证据：[启动日志](evidence/cow/qemu.log)、[构建日志](evidence/cow/build.log)、[结果 JSON](evidence/cow/summary.json)。

![COW 独立测试日志摘录](images/cow-result.png)

### 8.7 Dirty COW 类错误模拟及其边界

指导书要求参考 Dirty COW，尝试模拟错误及解决方案。它提醒我们：曾经通过权限检查或取得页面引用，不意味着映射状态改变后仍可以对旧页写入。Linux Dirty COW 涉及页面获取、文件映射和失效等具体并发路径；本实验没有相同的 get_user_pages、madvise 和文件后备机制，因此不是 CVE-2016-5195 的真实复现。

独立内核测试提供两组确定性教学模拟。第一组故意对共享只读页进行未经检查的内核别名写入，其他共享者也观察到污染，说明仅靠用户 PTE 无 W 不能约束错误的内核直接写。复原后改走 copy_to_user，要求拒绝请求并保留所有共享者的内容。

第二组按顺序重放旧指针交错：写入方保留旧共享页别名；随后其虚拟映射被换到另一物理页；最后沿旧别名写入。当前映射不变，其他共享者却被污染。复原后走修复路径，重新验证当前 VMA/PTE 并拒绝只读写入，避免使用过期页面指针。

这是固定次序构造竞争窗口，不是概率性多线程竞态测试。当前单核、不可抢占内核中，权限检查后到页分离、重新取映射、写入的过程由本地中断保护。推广到多核需要页表锁、原子引用计数、page pin 生命周期和跨核 TLB 失效；关闭本 CPU 中断不能保护其他 CPU。

### 8.8 COW 的 spec、最终提示词与迭代

以下根据实际任务约束整理，不作为逐字保存的历史聊天记录：

```text
[任务] 普通 fork 用 COW，CLONE_VM 语义不变。
[依赖] Sv39 RSW 位、Page.ref、page_insert、VMA、store fault、copy_to_user。
[规格] 父子撤 W、设 COW；真正只读不设标记；嵌套 fork 保留标记；
       共享写复制，独占写原地升级；OOM 不破坏旧映射；改 PTE 后刷新 TLB。
       写故障重试原指令；内核回写先解决 COW，再取得最终物理页。
[约束] 原评分和用户用例保留；仅新增获准的 COW 独立测试。
[验收] 结构、实际用户故障、跨页回写、只读保护、OOM、完整回收，原 grade 仍通过。
```

先实现 fork 与用户写故障，再审查内核写路径，发现 wait 直接写指针会绕过 COW，于是统一 copyout。之后加入嵌套 fork、ref=1、跨页与 OOM，最后补上未经检查别名写及旧指针交错模拟。每类检查对应不同失败条件，不只重复打印通过。

### 8.9 双重 GDB：实际复用了什么资源

重新检查 GitHub 已有实验后，找到 Lab2/3 的 build-debug-qemu.sh、qemu_host.py、qemu_mmu_debug.py 和 MMU 调试记录。原 WSL 磁盘中也已有 QEMU 6.2.0 匹配源码、未剥离调试构建、gdb 和 gdb-multiarch。最初仅检查新 ZIP 而认为缺少材料，搜索范围不足；以本次实际核对及运行结果为准。

WSL 本身仍无法启动。本次创建原 WSL VHDX 的独立 qcow2 写入层，用 x86 QEMU TCG 启动 Linux，复用已有工具；原盘作为只读基底，不修改其内容。该环境使用 IDE 根盘，因为已有启动内核未提供所需 virtio 根盘驱动。这是宿主环境适配，不改变 uCore 的 RISC-V 平台。

```text
Windows
  └─ x86 QEMU TCG → Linux 调试快照
       ├─ native gdb → QEMU 6.2 C 源码/宿主进程
       │                  └─ RISC-V uCore → U 态 hello
       └─ gdb-multiarch → QEMU remote stub → 客体寄存器/符号
```

两份 GDB 面向同一 RISC-V 模拟器的不同层次。客体 PC 是 RISC-V 虚拟地址；宿主 PC 是执行 QEMU C 或生成代码的 x86 地址。外层 x86 QEMU 只承载环境，不是本次源码断点目标。

QEMU 6.2 源码来自 Lab2 已有脚本固定的官方包，SHA256：68e15d8e45ac56326e0b9a4afa8b49a3dfe8aba3488221d098c84698bca65b45。本次没有修改 QEMU 源码来制造结果。

### 8.10 TCG 翻译与实际异常执行

TCG 把客体指令解码成中间操作，再生成宿主代码，通常以 TB（Translation Block，翻译块）缓存执行。命中 trans_ecall 表示正在翻译，不表示异常进入已经完成；缓存 TB 再次运行也不一定重新命中翻译函数。

| QEMU 6.2 源码位置 | 阶段 | 关键行为 |
|---|---|---|
| target/riscv/insn_trans/trans_privileged.c.inc：trans_ecall | 翻译 | generate_exception 生成异常路径 |
| 同文件：trans_sret | 翻译 | 生成 helper_sret 调用，终止当前 TB、禁止继续按旧状态链接执行 |
| target/riscv/cpu_helper.c：riscv_cpu_do_interrupt | 运行时 | 按特权级区分 ECALL 原因、检查委托、更新 CSR 和 PC |
| target/riscv/op_helper.c：helper_sret | 运行时 | 检查权限，恢复 SIE/SPIE/SPP 和特权级，返回 sepc |

trans_ecall 先生成通用 ECALL 异常，运行时才按 U/S/M 模式区分。断点结合 priv=U、目标用户 PC 和 cause=8 过滤，避免误把 OpenSBI 固件调用当成用户系统调用。

异常进入 S 模式的路径保存原 PC 到 sepc，记录 scause，把 SIE 存入 SPIE、原模式存入 SPP，清 SIE，再设置 PC=stvec 对应入口和模式 S。硬件不自动将 sepc 加 4；这是 uCore 的软件工作。

helper_sret 检查权限、返回地址和 TSR 等条件，读取 sepc，执行 SIE←SPIE、SPIE←1、SPP←U，并恢复先前特权级。helper 返回目标后由生成代码完成 PC 转移。因此仅观察 helper 内模式已改变还不够，还需在客体核对实际下一条指令。

上次 MMU 双 GDB 同样发生在 TCG 执行框架内：访存来自翻译后的代码，TLB miss 和权限失败可进入 softmmu/helper 慢路径。但 TCG 的指令翻译和 MMU 的地址翻译是不同工作，不能把命中其中一类函数当成另一类的证据。

### 8.11 一次 getpid 的完整状态链

用户 ELF 字节嵌入内核，不表示用户调试符号自动加入 bin/kernel。客体脚本额外加载 obj/__user_hello.out，用 objdump 定位 sys_getpid 中真实 ecall 和 __trapret 中 sret，避免硬编码不同编译器产生的地址。内核 syscall 断点通过源文件限定，避免选到同名用户库符号。

本次实际 ecall 地址为 0x80009e，恢复位置为 0x8000a2，调用号为 18，用户 PID 为 2。最终源码的观察如下：

| 观察点 | 关键值或关系 | 谁完成转换 |
|---|---|---|
| 用户 ecall 前 | a0=18，sp=0x7fffffe0，sscratch=0xffffffffc0512ec0 | 用户库及上次返回 |
| 目标 ECALL 的硬件入口 | 宿主记录 sepc=0x80009e、scause=8、PC=stvec；换栈随后由汇编完成 | 模拟硬件；原因值来自宿主目标断点 |
| 内核 syscall | tf.epc=0x8000a2，tf.gpr.sp 保留用户 sp，sscratch=0 | SAVE_ALL、exception_handler |
| sret 前 | a0=2，sepc=0x8000a2，sp 为原用户值，SPP=0 | syscall、RESTORE_ALL |
| 返回用户 | PC=0x8000a2，a0=2，sp 不变 | sret 及生成代码 |

sscratch 不是永远保存同一个栈：用户运行时提供下次内核入口栈位置；进入内核保存用户 sp 后清零，使内核嵌套异常沿当前栈运行；返回 U 态前重新设置。context 用于调度切换，trapframe 用于完整 Trap 现场，本次观察也解释了为何不能只保留其中一个。

日志核对补充：客体日志中标为 HARDWARE TRAP ENTRY 的一次暂停实际显示 scause=0x8000000000000005，即 S 定时中断，不能把这次暂停称为纯粹的目标 ECALL 现场。客体脚本只断言了入口 PC 和 sepc，未断言 scause。用户 ECALL 原因 8 和 U→S 的直接证据来自宿主目标运行时断点；客体记录确认内核 syscall 分发及后续返回。入口断点可能遇到其他 Trap，需结合真实原因值判断，不能仅凭阶段标签或 PASS 文本。这也是当前客体自动检查的局限。

![系统调用的状态与执行层次](images/ecall-flow.png)

### 8.12 实际调试问题与复现

| 问题 | 定位 | 调整 |
|---|---|---|
| 调试启动超时 | 双层软件模拟与宿主载入符号较慢 | 增大有界等待，仍保留超时失败 |
| Python 断点排入错误事件 | stop 回调与独立原生条件的交互不符预期 | 在回调中明确检查条件，命中后禁用 |
| 宿主暂停引起大量定时中断 | 源码单步的延迟影响虚拟时钟 | 调试专用 -icount shift=0,sleep=off |
| ecall 单步跨完整个处理过程 | QEMU 6.2 同步异常的单步停止行为 | 精确 stvec 入口断点，直接核对现场 |
| helper_sret 的 finish 跳过期望边界 | TCG 生成代码缺普通 C 展开链 | 源码 next 到 set_mode 执行后，客体独立核对返回 |
| sret 单步没有预期停止 | 旧 QEMU TB 退出与单步组合 | 精确用户返回地址断点，继续后核对栈和结果 |

-icount 只用于源码观察，原评分和 COW 独立测试仍使用普通 QEMU 时间模型。脚本先设置两个翻译断点，目标 ecall 被翻译后才启用异常运行时断点，避免在大量固件调用处产生无意义停顿。

Linux 中需安装 RISC-V 裸机工具链、gdb-multiarch、宿主 gdb 和带符号的 QEMU。复用 [Lab2 构建脚本](../../lab2/code/tools/build-debug-qemu.sh) 后，在仓库根目录执行：

```bash
cd lab5/code
make clean
make -j2 RISCV_ARCH=rv64imac
python3 tools/dual_gdb_ecall.py \
  --qemu "$HOME/.cache/oslab/qemu-6.2.0/build-debug/qemu-system-riscv64"
```

本次 Linux 的 GCC 10 使用 rv64imac；新 GCC 可用默认架构选项。必须 clean 并恢复默认 hello，不能沿用 grade-cow 镜像。

[dual_gdb_ecall.py](../code/tools/dual_gdb_ecall.py) 协调两份 GDB，[guest_ecall.py](../code/tools/guest_ecall.py) 检查客体现场，[qemu_ecall_host.py](../code/tools/qemu_ecall_host.py) 检查模拟器源码状态。成功条件同时要求客体标记、宿主标记和 QEMU 内存回收标记，不能仅凭 GDB 返回 0：source Python 报错时某些 GDB 批处理仍可能返回 0。

本次三项均通过。原始日志：[客体 GDB](evidence/dual-gdb/guest-gdb.log)、[宿主 GDB](evidence/dual-gdb/host-gdb.log)、[同次 QEMU](evidence/dual-gdb/qemu.log)。配图为原始日志的排版摘录，不伪装成交互终端截图。

![双重 GDB 实际结果摘录](images/dual-gdb-result.png)

工具版本、内核及关键源码哈希见 [environment.log](evidence/dual-gdb/environment.log)，同次构建和运行输出见 [build-and-run.log](evidence/dual-gdb/build-and-run.log)。日志配图可用 `python lab5/report/render_evidence.py` 重建，需要 Pillow；状态/流程图保留 DOT 图源，可用 Graphviz 重新渲染。

## 九、重要知识点与 OS 原理的对应

| 实验中的对象或机制 | OS 原理知识点 | 联系与差异 |
|---|---|---|
| U/S、ecall/sret | 特权隔离与受控入口 | 实际通过 CSR 和异常机制进入内核；不是普通函数调用 |
| syscall 分发表 | 系统调用 ABI | 寄存器约定使用户库与内核一致；不等于通用 Linux ABI |
| ELF 装载 | 程序与进程的区别 | 静态文件转为有页表、栈、现场的运行实体 |
| mm/VMA/PTE | 地址空间、区域描述与分页 | VMA 表示合法区间，PTE 表示实际映射与硬件权限 |
| fork 与 COW | 进程复制、延迟分配与隔离 | 初始共享物理页，写入后分离；CLONE_VM 则共享同一地址空间，语义不同 |
| sscratch 双栈 | 用户态陷入时的内核栈保护 | 不直接在不可信用户栈上保存内核现场 |
| context/trapframe | 上下文保存恢复 | 正常切换与异步 Trap 需要不同范围的状态 |
| wait_state 与 wakeup | 阻塞、等待和唤醒 | 需防止检查条件与进入睡眠之间丢失通知 |
| ZOMBIE 与 do_wait | 生命周期与延迟回收 | 用户空间先释放，活动内核栈由其他执行流回收 |
| init 收养 | 父子关系与孤儿回收 | 防止子进程因父先退出而永久无人回收 |
| SLOB 与 trim | 堆分配和物理页回收 | 对象已释放与整页已归还不是同一个层次 |

## 十、原理中重要但本实验未覆盖的内容

本次未实现完整文件系统上的 exec、动态链接、多线程进程与线程组语义、通用信号机制、多核同步和 TLB 跨核失效、内核可抢占调度、复杂公平调度、页面置换与磁盘后备、完整文件后备共享映射与 Linux 级 COW 并发协议。它们与本章概念有联系，但不应通过函数名或预留结构字段推断已经存在。

## 十一、证据、结论与回查路径

| 证据 | 支持的结论 | 回查位置 |
|---|---|---|
| 原包一致性 JSON | 原始 test_lab5、注入器与用户用例未被替换；COW 测试为单独授权新增 | tools/ 与 user/*.c |
| 完整 grade 日志 | 原包 13 个程序和注入断言的评分结果 | 模块一至四与评分脚本 |
| 普通启动日志 | hello 实际在 U 模式服务链上输出并完成回收 | user_main、load_icode、Trap 返回 |
| forktree、waitkill 日志 | 多层后代收养及等待中终止的运行结果 | do_exit、do_wait、do_kill |
| 首轮失败日志 | 优化、字符交错和堆页驻留的实际问题 | Makefile、时钟调度、kmalloc_trim |
| COW 自测、用户日志与计数 | 延迟复制、实际写故障、内核回写、OOM 与完整回收 | copy_range、cow_resolve_write、copy_to_user |
| 两份 GDB 和同次 QEMU 日志 | 翻译与运行时均观察到 U→S→U；返回 PC/结果/栈一致 | trans_ecall、do_interrupt、helper_sret、Trap 汇编 |

独立 COW 用例和双重 GDB 的原始日志另行保存，不能用一份总分代替对扩展机制的检查。
