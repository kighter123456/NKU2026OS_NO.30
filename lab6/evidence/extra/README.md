# 调度扩展测试

从 `lab6/evidence/extra` 运行。使用临时源码副本、单核 QEMU 和原版 OpenSBI。每次都从空构建目录开始，默认内核仍加载 `priority` 并选择 Stride。

```sh
python3 -B order.py
python3 -B sjf.py
python3 -B bench.py "$(mktemp -d)"
```

[先来先服务](fifo.log)和[短作业优先](sjf.log)使用实际内核线程，打印 `任务名@tick`。每个线程退出前检查自身只被选中过一次，且没有时钟抢占请求。SJF 在第一次唤醒前设置估计，实际工作量独立传入。

[统一测试入口](../../code/kern/schedule/sched_bench.c)由 `SCHED_BENCH` 打开。编译时另选 `TEST_FIFO`、`TEST_SJF`、`TEST_RR` 之一或省略策略开关使用 Stride。每份工作执行 2000 组各 10000 次的相同循环，SJF 事前按每份 5 tick 估计。内核线程在每组末尾检查调度请求。调度器不抢占内核任意位置。每次先创建三个睡眠线程，填好估计和权重，统一放行第 0 tick 的任务，其余由时钟唤醒。最后一个完成者唤醒 init，再集中输出并回收。

- `equal` 为 4/4/4 份，`mixed` 为 8/2/1 份，`stagger` 为 4/4/4 份且分别在 0/2/4 tick 到达，`weighted` 为 4/4/4 份且权重 1/2/4。其余参数默认为同时到达、权重 1。
- [原始日志与数据](runs/)按策略分开。每行 `BENCH` 依次记录负载、轮次、任务、到达、首次运行、完成、运行、就绪等待、切入次数、首个任务完成前获得的 tick。时间相对该轮开始，计量单位为 tick。四组工作线程首次唤醒后持续计算，未主动阻塞。实际切入次数包含首次切入，排除连续选中自己和切回 init。
- [逐任务表](runs/tasks.csv)另算响应和周转。[汇总表](runs/summary.csv)先在每轮对三个任务取平均时间、累计切入次数，再对三轮求均值和极差（`_range`）。吞吐量为每轮 3 除以最后完成时刻，单位为任务/tick。份额以首个任务完成前的运行 tick 总和为分母，分批到达时也包括早到者独占的时间。
- 混合负载的平均周转从 FIFO 的 46.78 降至 SJF 的 24.11 tick。相同工作量下，RR 的平均响应为 5 tick，FIFO 为 19 tick。结论限于这些负载及本机时钟粒度。

## 简化 CFS 和睡眠测试

```sh
python3 -B bench.py "$(mktemp -d)" --cfs
python3 -B cfs_edges.py
```

`TEST_CFS` 用链表扫描最小虚拟时间。它与另外三个策略开关互斥。使用 `--cfs` 跑 CFS 的四组标准负载及睡眠负载，再对 RR 单独复测睡眠负载。B 在前三份计算结束后各睡眠 3 tick，时钟重新唤醒它。`SLEEP` 行记录轮次、任务、阻塞、唤醒和恢复运行的时刻。睡眠时间单列，满足周转等于运行、等待和睡眠三项之和。

参见[任务明细](cfs/tasks.csv)、[均值与极差](cfs/summary.csv)、[CFS 唤醒](cfs/CFS-sleep.log)和 [RR 唤醒](cfs/RR-sleep.log)。9 次唤醒后到重新运行的平均间隔分别为 0.89 和 4.56 tick。CFS 的等权份额为 33.74%、33.13%、33.13%，权重 1/2/4 时为 14.71%、29.41%、55.88%。[独立边界测试](cfs/edges.log)覆盖空队列下界、同值次序、零与极大权重、唤醒放置和原版 priority。

关闭扩展开关后，默认策略恢复到 Stride。[无跟踪运行](final-priority.log)、[调度器注入测试](final-injected.log)和[适配启动后的评分](final-grade.log)均已通过。评分命令和本机启动参数见 [Stride 记录](../stride/README.md)。
