# Lab5：用户程序、COW 与双重 GDB

四个必做模块、COW 选做及双重 GDB 源码调试均已完成。最终原包评分 **130/130**；独立 COW 测试、原有 forktree/waitkill 和默认 hello 均通过，退出后资源检查通过。

- [完整实验报告](report/report.md)：整体逻辑、模块实现、spec/提示词、迭代、思考题、COW 状态机、受控错误模拟、TCG 和调试细节。
- [小组分工与交接](分工.md)：A/B/C 的对应源码、报告责任和答辩验收。
- [课程末尾问题讲解](课程末尾问题讲解.md)：按指导书末尾问题解释概念、因果关系、对应文件及答辩回答。
- [原评分日志](report/evidence/lab5-grade.log)、[COW 结果](report/evidence/cow/summary.json)、[双 GDB 日志](report/evidence/dual-gdb/)。

## 编译和普通运行

Linux 或 MSYS2 中需先安装 RISC-V 裸机 GCC/binutils、make、Python 3 和 qemu-system-riscv64。在本实验目录执行：

```bash
cd code
make clean
make -j4
make qemu
```

默认执行 hello，最后应有 `hello pass.`、`all user-mode processes have quit.` 和 `init check memory pass.`，随后正常关机。MSYS2 工具链可先执行 `export PATH=/ucrt64/bin:/usr/bin:$PATH`；旧 GCC 10 可传 `RISCV_ARCH=rv64imac`。

## 原评分与独立 COW 测试

两种测试分开运行：

```bash
GRADE_BRKFUN= make grade
make grade-cow
```

`GRADE_BRKFUN=` 选择无 GDB 模式，取消启动暂停，等待 QEMU 实际退出，并保留超时和异常退出失败。原字符串条件、禁止输出、分值和注入断言均保留。安装了跨 RISC-V GDB 时也可使用原断点模式，本次原评分记录来自无 GDB 模式。

原 `test_lab5.c`、`test_lab5.h`、`inject.py` 和原有 15 个 `user/*.c` 与 ZIP 原件逐字节一致，见 [完整性记录](report/evidence/original-tests-integrity.json)。用户明确授权后新增 `user/cowtest.c`、`kern/cowcheck/cowcheck.c` 和独立运行器，不改原评分用例，也不为其他缺失用例自行补写测试。

COW 检查包含真实用户写故障、父子及嵌套隔离、内核 wait 回写、跨页回写、真正只读保护、ref=1 原地升级、真实 OOM 与回收。Dirty COW 类问题使用确定性教学模拟解释，不声称复现 Linux CVE。

仅原 divzero 编译单元使用 -O0，以保留其预期观察的 RISC-V DIV 指令；原 C 的除零表达式属于未定义行为，源码和期望未修改。该差异与所有评分启动调整均在报告中说明。

## 选择已有用户程序

```bash
make build-forktree
make qemu
make build-waitkill
make qemu
```

切换测试宏不一定使所有对象重新编译。独立 COW 测试后，应清理并恢复默认程序：

```bash
make clean
make -j4
make qemu
```

## 双重 GDB 源码调试

需要 Linux、gdb、gdb-multiarch 及带调试符号的 QEMU 6.2.0。复用 [Lab2 构建脚本](../lab2/code/tools/build-debug-qemu.sh)，不必提交模拟器源码和构建产物。

```bash
make clean
make -j2 RISCV_ARCH=rv64imac
python3 tools/dual_gdb_ecall.py \
  --qemu "$HOME/.cache/oslab/qemu-6.2.0/build-debug/qemu-system-riscv64"
```

脚本同时检查 TCG 翻译、QEMU 异常运行时、客体内核分发和 sret 返回用户的 PC/栈/返回值。调试专用 icount 与精确入口/返回断点用于处理旧 QEMU 的单步行为，具体观察与局限见报告第八节。实际环境及源码哈希见 [environment.log](report/evidence/dual-gdb/environment.log)。
