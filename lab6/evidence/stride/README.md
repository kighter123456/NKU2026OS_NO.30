# Lab 6 第三阶段 · Stride 与 RR 对照

## 两种策略的实测结果

[RR 原始日志](../rr/priority.log)和 [Stride 原始日志](priority.log)均来自单核 QEMU 8.2.2，使用默认 OpenSBI、5 tick 时间片和原版 [priority.c](../../code/user/priority.c)，未注入测试或跟踪代码。两次启动分别显示 `RR_scheduler` 和 `stride_scheduler`，运行的用户程序均为 `priority`。页分配、页表和 VMA 检查通过，父进程回收完五个子进程，最后打印 `init check memory pass.`。

按父进程 `main: pid` 的顺序将 PID 对应到权重。时间列记录父进程从 `waitpid` 返回后读到的毫秒数。每组都以该组权重 1 的 `acc` 为分母，父进程的权重 6 不参与计算。

| 权重 | PID | RR acc | RR 时间（ms） | RR 相对值 | Stride acc | Stride 时间（ms） | Stride 相对值 |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 3 | 676000 | 2020 | 1.000 | 324000 | 2010 | 1.000 |
| 2 | 4 | 684000 | 2020 | 1.012 | 508000 | 2020 | 1.568 |
| 3 | 5 | 684000 | 2020 | 1.012 | 668000 | 2020 | 2.062 |
| 4 | 6 | 680000 | 2020 | 1.006 | 840000 | 2020 | 2.593 |
| 5 | 7 | 664000 | 2020 | 0.982 | 1016000 | 2020 | 3.136 |

RR 的整数输出为 `1 1 1 1 1`，Stride 为 `1 2 2 3 3`。RR 的工作量接近均分，Stride 的工作量随权重上升，但短时结果与理想比例存在明显偏差。`acc` 统计循环次数，`sched result` 还做了整数舍入，二者都不能直接给出精确 CPU 时间。

### 短时偏差与延长观测

一个 tick 对应 10 ms，2 秒只有约 40 个完整时间片。子进程第一次被选中时仍使用 [alloc_proc](../../code/kern/process/proc.c) 设置的默认权重 1，运行后才调用 `lab6_setpriority(i + 1)`。因此五个子进程先各获得一次按相同步长记账的机会。每个子进程每 4000 次循环检查一次全局时钟，超过共同截止时刻便退出，最后一次选中可能只用了很短时间。

在临时副本中，退出前读取 PCB 的 `runs`，记录选中次数，包括连续选中同一进程的情况。第二次只将副本里的 `MAX_TIME` 从 2000 改为 20000。下表是独立复测，两次都完成回收。

| 观测窗口 | 权重 1～5 的选中次数 | 权重 1～5 的相对工作量 |
|---|---|---|
| [2 秒](priority-2000.log) | 4、7、9、11、13 | 1.000、1.568、2.136、2.654、3.185 |
| [20 秒](priority-20000.log) | 28、55、81、107、133 | 1.000、1.931、2.892、3.861、4.785 |

延长观测后，首次分配和末次不足一个时间片的影响减小，整数输出变为 `1 2 3 4 5`。另用五个从一开始就具有固定权重的模拟 PCB 重复选择、出队和入队共 15000 次，选中次数恰为 1000、2000、3000、4000、5000。此项单独检验选择和记账逻辑。

## 调度路径与份额推导

[通用调度框架](../../code/kern/schedule/sched.c)先初始化调度类和运行队列。P3.1 保持 RR，P3.2 仅切换 `sched_init` 中的类指针。[RR](../rr/README.md) 用队尾入队、队首选择。[Stride](../../code/kern/schedule/default_sched_stride.c) 用斜堆保存就绪进程，插入和删除都回写堆根并更新归属与计数。保留有效剩余时间片及累计值。时钟只递减时间片并在耗尽时置 `need_resched`。`schedule` 让仍可运行的普通进程回队，选取堆根，给它累加一次步长，随即将它摘出。空队列回退到 idle。

设有效权重为 `w_i = max(1, priority_i)`，步长为 `s_i = max(1, floor((2^31 - 1) / w_i))`，最大步长为 S。假定初值相同、权重固定、进程始终就绪，且每次都用完整的等长时间片。

1. 用未回绕的累计值推导。初始极差为 0。若本轮最小值为 m，所有累计值都在 [m, m + S]，只给最小者增加不超过 S 的步长，更新后所有值仍在该区间。归纳可知极差始终不超过 S。
2. 选中 `n_i` 次后，累计增量为 `n_i × s_i`。任意两项的差均不超过 S，随选择次数增多，固定差距占比趋于零。因此选中次数之比趋近步长的反比，等长时间片下的 CPU 份额近似正比于权重。
3. 整除会截断，特别大的权重还会触及最小步长 1，因而多个权重可能共享相同步长。阻塞、晚加入或动态改权会改变上述前提。长时间睡眠的进程重新入队时可能落后太多，固定队列的极差证明不能覆盖这一情况。

`uint32_t` 自然回绕。比较时先做无符号减法，再以 `int32_t` 解释差值。真实差距小于 `2^31` 时可跨零判断先后，例如 `0xfffffff0` 先于 `0x10`。恰好相差半圈时方向有歧义。[斜堆合并](../../code/libs/skew_heap.h)直接判断返回值是否等于 `-1`，所以比较器统一返回 `-1、0、1`。

## 评分与复现

原先执行 `make grade GDB=gdb-multiarch` 时，[评分进程](rr-original-grade.log)在 17 秒超时后终止。[启动日志](rr-original-boot.log)显示 OpenSBI 的 `Domain0 Next Address` 为 0，未到达内核。使用 [QEMU 启动适配脚本](qemu-kernel.py)将 `-device loader,file=bin/ucore.img,addr=0x80200000` 换成常规 `make qemu` 使用的 `-kernel bin/ucore.img`，下一跳恢复为 `0x80200000`。保留其余参数、注入代码、评分规则与用户用例。

| 默认调度类 | 适配启动后的评分 | 两类调度器测试及额外检查 |
|---|---|---|
| RR（`1d91cfa`） | [60/60](rr-grade.log) | [均通过](rr-injected.log) |
| Stride | [60/60](stride-grade.log) | [均通过](stride-injected.log) |

在项目的 `lab6/code` 下运行以下命令。`grade.sh` 使用临时评分目录和 `gdb-multiarch`。`verify.py` 在副本中运行原有注入脚本，额外检查空堆、非根删除、堆根替换、跨零比较、零与极大权重、重新入队、时间片及长期份额。`measure.py` 仅在临时副本中增加退出记录和调整截止时刻。原始终端日志含零字节，可用 `grep -a` 查看。

```sh
out=$(mktemp -d)
make clean && make build-priority && make qemu
sh ../evidence/stride/grade.sh
python3 ../evidence/stride/verify.py "$out/stride.log" --edges
python3 ../evidence/stride/measure.py "$out"
```

从最终版本复测切换前的 RR 时，在同一目录接着运行以下命令。将 `1d91cfa` 的代码导出到临时目录，工作区保留当前配置。

```sh
mkdir -p "$out/rr/code" "$out/rr/evidence"
git -C ../.. archive 1d91cfa:lab6/code | tar -x -C "$out/rr/code"
cp -R ../evidence/stride "$out/rr/evidence/"
sh "$out/rr/evidence/stride/grade.sh"
python3 "$out/rr/evidence/stride/verify.py" "$out/rr.log" --edges
```

编译时 `user/testbss.c:29` 的数组越界警告来自原始测试。正式代码保留该测试及原评分脚本。
