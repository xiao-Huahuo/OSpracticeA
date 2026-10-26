/* ID 9 两级优先级验收：短窗口检查高优先级先运行，长窗口检查低优先级经老化获得 CPU。
 * 两个子进程只做计算并在统一截止时刻退出，父进程用课程 schedstat 接口取真实 tick。 */
#include "common.h"

/* 子进程继承父亲设好的基础优先级；定时计算直到截止，退出码交给父进程回收核对。 */
static void
run_until(unsigned long deadline)
{
  burn_until(deadline);
  exit(0);
}

int
main(void)
{
  int own_ticks, own_slice;
  /* 先检查观测与配置接口的正常/错误边界；时间戳用于约束子进程生命周期。
   * 无效票数和负休眠均返回错误，零休眠直接成功，不改变后续优先级实验。 */
  ASSERT(schedstat(-1, &own_ticks, &own_slice) == 0, "自身统计不可读");
  ASSERT(schedstat(999999, &own_ticks, &own_slice) == -1, "无效 PID 未拒绝");
  ASSERT(schedstat(-1, (int *)~0UL, &own_slice) == -1, "非法用户指针未拒绝");
  ASSERT(setickets(0) == -1 && pause(-1) == -1 && pause(0) == 0,
         "参数边界未拒绝");
  unsigned long deadline = deadline_after(30);

  /* 先在低档创建低优先级子进程，再把父亲与第二个子进程设为高档。
   * 子进程从 fork 起就携带对应基础优先级，避免第一次运行前的默认档位污染统计。 */
  ASSERT(setickets(1) == 0, "低档设置失败");
  int low = fork();
  ASSERT(low >= 0, "低档 fork 失败");
  if (low == 0)
    run_until(deadline);
  ASSERT(setickets(2) == 0, "高档设置失败");
  int high = fork();
  ASSERT(high >= 0, "高档 fork 失败");
  if (high == 0)
    run_until(deadline);

  /* 4 tick 短窗口小于老化门槛，比较两个子进程实际得到的 CPU 时间。
   * 再休眠 16 tick，低档连续等待达到 8 tick 后应被提升并至少运行一次。 */
  pause(4);
  int early_high = cpu_of(high), early_low = cpu_of(low);
  ASSERT(early_high >= 2 && early_high > early_low, "高档没有优先运行");
  pause(16);
  int aged_high = cpu_of(high), aged_low = cpu_of(low);
  ASSERT(aged_high > early_high && aged_low > early_low,
         "老化后低档仍未获得 CPU");

  /* 父进程按退出码回收两名子进程，确认调度观测没有破坏 wait 的所有权交接。
   * 输出两段独立结果，现场可对应高档占用和老化解除饥饿两个验收问题。 */
  int status = -1;
  ASSERT(wait(&status) > 0 && status == 0, "首次回收失败");
  ASSERT(wait(&status) > 0 && status == 0, "二次回收失败");
  printf("RESULT priority_early = %d:%d\n", early_high, early_low);
  printf("RESULT priority_aging = %d:%d\n", aged_high, aged_low);
  PASS("priority9");
  return 0;
}
