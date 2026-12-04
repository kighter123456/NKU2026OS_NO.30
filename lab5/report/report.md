# Lab5 用户程序 实验报告

## 实验基本信息

| 项目 | 内容 |
|---|---|
| 实验 | RISC-V uCore Lab5：用户程序 |
| 日期 | 2026-12-04 |
| 小组成员学号 | 2411520、2412267、2414067 |
| 本次实现 | 2412267 使用 Codex 辅助完成四个必做模块；Lab2～4 功能按已有代码迁移 |
| 原始材料 | 用户提供的 lab5.zip，内部目录为 lab5_new |
| 目录 | ../code 为源码，本目录为报告和验证证据 |

本次按指导书四个必做模块组织实现。代码中的 lab5 注释保留，并将 YOUR CODE 替换为本次实现者学号。历史模块继续保留原分工来源，不将本次工作描述成其他组员已完成的工作。

范围必须分清：四个必做模块已经实现；COW 为选做，未实现；指导书“双重 GDB”分支因缺少匹配的 QEMU 源码、宿主调试符号及 RISC-V GDB，未执行。该缺失已经通知用户，没有自行补造测试文件和调试结果。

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
| AI 编程工具 | Codex 桌面应用，GPT-6 系列代理 |
| 评分来源 | 压缩包原有 tools/test_lab5.c、test_lab5.h、inject.py、grade.sh |

原包含系统调用框架、15 个用户程序、测试和注入脚本，本次没有新增测试源文件。完整性记录见 [original-tests-integrity.json](evidence/original-tests-integrity.json)：两份 test_lab5 文件、inject.py 及原有用户测试程序均与压缩包一致。修改的 user/libs 是正式用户库，不是测试用例。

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

实现中发现原用户库有两个问题：无论实际参数有多少都从可变参数列表读五项，以及用 sd 将 8 字节结果写进 4 字节 int。最终改成固定宽度的寄存器操作数，并补全现有头文件和用户库中的 exec 接口，未新增测试文件。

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

dup_mmap 按 VMA 顺序复制区间和权限，copy_range 再按页处理映射。普通 fork 分配新物理页、复制整页内容，并以原来的读写执行权限建立子映射；这属于立即复制，不是 COW。

```text
父虚拟页 A → 父物理页 P     fork 后：子虚拟页 A → 新物理页 Q
                    P 的内容复制到 Q
后续父写 P 与子写 Q 相互独立；两者虚拟地址可以相同。
```

复制中途失败时，调用者释放已建立的用户映射和空表页，再释放根和 mm。exit_range 已修正为：检查所有表项确实为空才回收上层表，不能因为局部区间清空，就释放仍承载其他 VMA 的表页。

```text
[任务] 实现 do_fork、copy_mm、dup_mmap、copy_range。
[依赖] 复用页映射和引用计数、PCB、context、trapframe 及父子链接口。
[要求] 普通 fork 复制数据页；CLONE_VM 共享 mm 并维护计数；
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

每项保留原有用户程序输出检查，以及 Process Create、Syscall、Process Control 三组注入断言。最终结果为 **130/130**，见 [lab5-grade.log](evidence/lab5-grade.log)，逐程序日志保存在 [evidence/grade](evidence/grade/)。

![原包评分日志摘录](images/grade-result.png)

配图由本次保存的原始日志直接排版生成，用于阅读核对，原始文本仍保留。

测试程序必须真实进入 QEMU 执行。无 GDB 模式会检查模拟器退出和超时；既没有伪造 PASS 输出，也没有通过修改预期字符串让评分通过。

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

## 七、指导书思考题：用户程序何时预先加载

Makefile 先把 user/ 中的程序与用户库编译为 ELF，再在链接内核时把这些 ELF 当作 binary 输入，形成 _binary_obj___user_*_out_start 和 size 符号。QEMU/OpenSBI 装入内核镜像时，这些 ELF 原始字节就已经随内核一起进入物理内存，早于 user_main 和 load_icode。

但“ELF 字节已经在内存”与“用户进程地址空间已经建立”是两件事。user_main 选定二进制，load_icode 才分配用户页、复制段内容、清零 BSS、设置用户栈和权限，然后 sret 才执行用户入口。

常见操作系统从文件系统查找可执行文件，读取 ELF，可能结合按需分页、动态链接和共享库。Lab5 尚无完整文件系统装载链，将程序内嵌能减少磁盘、路径查找等依赖，让本章专注权限切换、系统调用和进程生命周期。代价是程序集合与内核构建绑定，增加或更新程序通常需要重新链接镜像。

## 八、双重 GDB 分支与 COW 扩展的状态

### 8.1 双重 GDB 分支：缺少调试材料，未执行

指导书要求客体 GDB 观察 uCore 用户 ecall/sret，同时宿主 GDB 调试 QEMU 对这些指令的实现，需要与模拟器版本匹配的源码、宿主调试符号和跨 RISC-V 调试器。提供的 ZIP 不含这套材料，本次安装的宿主 GDB 也不支持 riscv:rv64，已通知用户。

本次的真实用户运行和评分不能替代双重 GDB 源码级跟踪。以下只说明后续调试应如何定位，不将其写成已执行的结果：加载 bin/kernel 的内核符号，再 add-symbol-file obj/__user_hello.out 加入用户 ELF 符号；在用户库的 ecall 前、内核 exception_handler/syscall 和 __trapret 的 sret 处分别观察 a0、sepc、sstatus、sp、sscratch。用户 ELF 嵌入内核不等于它的调试符号自动进入内核 ELF，必须额外加载。

TCG 是 QEMU 将客体指令翻译为内部操作并生成宿主可执行代码的机制。ecall 需要生成异常路径，进入模拟的 Trap 状态转换；sret 需要校验权限并恢复特权状态和 PC。地址翻译调试也发生在这种动态执行机制下，但页表遍历与权限检查属于地址翻译相关路径，不能与 TCG 的指令翻译当成一件事。具体 QEMU 函数名、断点地址和实际执行分支，须取得匹配源码并真实调试后记录。

### 8.2 COW：选做，未实现

当前 fork 立即复制物理页，不共享可写页。原包没有 COW 专门用例；按“不私自补充缺失测试文件”的约束，本次没有自建 COW 测试，也没有声称扩展完成。

概念上，COW 需要父子先共享只读页，区分“本来只读”与“因 COW 暂时只读”。写入触发页故障：若还被共享，分配新页、复制内容并建立可写映射；若只剩本进程引用，可安全转为独占可写。它还需要引用计数、权限、TLB、内核向用户页写入路径与错误回滚协同。

Dirty COW 所提示的风险不只是缺一条复制语句，而是并发写入、页面状态变化和权限检查之间出现竞争。没有实现与真实用例前，不能声称已经模拟该漏洞或验证修复。

## 九、重要知识点与 OS 原理的对应

| 实验中的对象或机制 | OS 原理知识点 | 联系与差异 |
|---|---|---|
| U/S、ecall/sret | 特权隔离与受控入口 | 实际通过 CSR 和异常机制进入内核；不是普通函数调用 |
| syscall 分发表 | 系统调用 ABI | 寄存器约定使用户库与内核一致；不等于通用 Linux ABI |
| ELF 装载 | 程序与进程的区别 | 静态文件转为有页表、栈、现场的运行实体 |
| mm/VMA/PTE | 地址空间、区域描述与分页 | VMA 表示合法区间，PTE 表示实际映射与硬件权限 |
| fork 与 page copy | 进程复制与隔离 | 同虚拟地址可映射不同物理页；本次立即复制，未做 COW |
| sscratch 双栈 | 用户态陷入时的内核栈保护 | 不直接在不可信用户栈上保存内核现场 |
| context/trapframe | 上下文保存恢复 | 正常切换与异步 Trap 需要不同范围的状态 |
| wait_state 与 wakeup | 阻塞、等待和唤醒 | 需防止检查条件与进入睡眠之间丢失通知 |
| ZOMBIE 与 do_wait | 生命周期与延迟回收 | 用户空间先释放，活动内核栈由其他执行流回收 |
| init 收养 | 父子关系与孤儿回收 | 防止子进程因父先退出而永久无人回收 |
| SLOB 与 trim | 堆分配和物理页回收 | 对象已释放与整页已归还不是同一个层次 |

## 十、原理中重要但本实验未覆盖的内容

本次未实现完整文件系统上的 exec、动态链接、多线程进程与线程组语义、通用信号机制、多核同步和 TLB 跨核失效、内核可抢占调度、复杂公平调度、页面置换与磁盘后备、通用共享内存及写时复制。它们与本章概念有联系，但不应通过函数名或预留结构字段推断已经存在。

## 十一、证据、结论与回查路径

| 证据 | 支持的结论 | 回查位置 |
|---|---|---|
| 原包一致性 JSON | 未私自新增或替换 test_lab5 与用户用例 | tools/ 与 user/*.c |
| 完整 grade 日志 | 原包 13 个程序和注入断言的评分结果 | 模块一至四与评分脚本 |
| 普通启动日志 | hello 实际在 U 模式服务链上输出并完成回收 | user_main、load_icode、Trap 返回 |
| forktree、waitkill 日志 | 多层后代收养及等待中终止的运行结果 | do_exit、do_wait、do_kill |
| 首轮失败日志 | 优化、字符交错和堆页驻留的实际问题 | Makefile、时钟调度、kmalloc_trim |

本报告明确区分已实现功能、已执行验证和缺材料的调试分支，后续取得调试资料后可继续补全双重 GDB 实验。
