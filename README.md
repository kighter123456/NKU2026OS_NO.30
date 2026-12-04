# NKU2026OS_NO.30

南开大学 2026 操作系统实验小组仓库。仓库根目录对应本地 `OSLab/`，每个实验放在独立子目录中。

## 实验目录

| 实验 | 说明 | 报告 |
| --- | --- | --- |
| [lab1](lab1/) | lab0 环境配置与 lab1 最小可执行内核、启动流程 | [lab1 实验报告](lab1/report/report.md) |
| [lab2](lab2/) | 物理内存管理 | [lab2 实验报告](lab2/report/report.md) |
| [lab3](lab3/) | 中断与异常 | [lab3 实验报告](lab3/report/report.md) |
| [lab4](lab4/) | 页映射与内核线程管理 | [lab4 实验报告](lab4/report/report.md) |
| [lab5](lab5/) | 用户进程、COW、双 GDB；原包评分 130/130 | [lab5 实验报告](lab5/report/report.md) |

运行与调试步骤见 [lab1 使用说明](lab1/code/README.md)，原始验证记录见 [lab1/code/evidence](lab1/code/evidence/)。

```text
root/
├── README.md
├── lab1/
│   ├── code/
│   └── report/
├── lab2/
├── lab3/
├── lab4/
└── lab5/
    ├── code/
    └── report/
```

各实验的构建和验证步骤见各目录 README。Lab5 已完成必做模块、COW 独立测试和双重 GDB 源码调试，详见其报告与分工文档。

## 编译与验证

在已安装 RISC-V 工具链、QEMU 和 GDB 的 Linux 环境中，从仓库根目录执行：

```bash
cd lab1/code
make
make grade
```

当前电脑也可在 PowerShell 中执行：

```powershell
wsl -d Ubuntu --cd "E:\桌面\OSLab\lab1\code" --exec make grade
```

## 版本管理

源码、实验报告和验证记录上传到 [GitHub](https://github.com/kighter123456/NKU2026OS_NO.30)。离线指导书 `lab2026-book/`、`lab2026-book.zip`、编译产物和 Python 缓存仅保留在本地，由忽略规则排除。
