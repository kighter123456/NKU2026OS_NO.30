#ifndef __KERN_SCHEDULE_SCHED_RR_H__
#define __KERN_SCHEDULE_SCHED_RR_H__

#include <sched.h>

// 各调度类的全局实例，定义分别位于对应的 default_sched*.c 中：
//   default_sched_class : Round Robin（Lab 6 功能模块二，TEST_RR）
//   stride_sched_class  : Stride（Lab 6 功能模块三，未定义 TEST_* 时的默认策略）
//   fifo_sched_class    : 先来先服务（Challenge 1 扩展，非抢占）
//   sjf_sched_class     : 短作业优先（Challenge 1 扩展，按 expected_ticks 估计）
//   cfs_sched_class     : 简化版 CFS（Challenge 2 扩展）
extern struct sched_class default_sched_class;
extern struct sched_class stride_sched_class;
extern struct sched_class fifo_sched_class;
extern struct sched_class sjf_sched_class;
extern struct sched_class cfs_sched_class;

#endif /* !__KERN_SCHEDULE_SCHED_RR_H__ */

