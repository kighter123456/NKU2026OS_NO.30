# Lab5：用户程序

四个必做模块已实现：系统调用、首个用户进程的创建与 ELF 装载、fork 地址空间复制、exit/wait/yield/kill 生命周期管理。

原包评分集通过 **130/130**。另外运行原包已有的 forktree、waitkill，验证多层子进程收养和等待中终止。结果见 [实验报告](report/report.md) 和 [评分日志](report/evidence/lab5-grade.log)。

## 文件

- `code/`：从用户提供的 lab5.zip 解压，并在指定位置完成实现。
- `report/report.md`：整体逻辑、四模块实现、规格与提示词、错误修复、思考题、验证与范围。
- `report/evidence/`：原包测试一致性记录、编译日志、启动日志、评分及附加原用例日志。

## 编译与运行

在 Linux 或 MSYS2 中，先确保 riscv64-unknown-elf 工具链、make、Python 3 和 QEMU 在 PATH：

```bash
cd code
make -j4
make qemu
GRADE_BRKFUN= make grade
```

普通启动默认执行 hello，最后应出现 `hello pass.`、`all user-mode processes have quit.` 和 `init check memory pass.`，随后正常关机。本实验已实现退出回收，不再沿用 Lab4 的退出 panic。

`GRADE_BRKFUN=` 选择无 GDB 模式：QEMU 不以 -S 暂停，评分等待其实际结束，并保留超时失败。若安装了 RISC-V GDB，也可使用默认 GDB 断点模式；当前 Windows 的宿主 GDB 不具备该目标架构。

MSYS2 UCRT64 工具链默认位于 `/ucrt64/bin`，可先执行：

```bash
export PATH=/ucrt64/bin:/usr/bin:$PATH
```

单独选择原有用例：

```bash
make build-forktree
make qemu
make build-waitkill
make qemu
```

恢复默认 hello：

```bash
make touch
make
make qemu
```

## 原包测试与环境修正

`tools/test_lab5.c`、`test_lab5.h`、`inject.py` 及 `user/*.c` 均与压缩包原件一致，未新增测试源文件。详见 [完整性记录](report/evidence/original-tests-integrity.json)。

评分脚本仅适配 QEMU 的 -kernel 启动及无 GDB 运行等待，原断言、输出条件与分值保留。原 divzero 用例的 `1 / zero` 在 C 中属于未定义行为，为观察它预期的 RISC-V DIV 指令，该编译单元单独使用 -O0；其他文件仍使用 -O2。

其余修正包括非叶 PTE 的规范标志、双栈返回、RV64 用户系统调用封装、空页表回收、SLOB 空闲整页归还和真实堆分配计数。详见报告的问题定位部分。

## 尚未完成的指导书分支

- 双重 GDB 分支：缺少匹配的 QEMU 源码、宿主调试符号和 RISC-V GDB，已通知用户；本次没有伪造源码级调试结果。
- COW 选做：当前采用立即复制。原包没有 COW 专门用例，未自行补写测试，也未将扩展标成完成。
