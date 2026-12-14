/* 单核基线使用的自旋锁与中断嵌套：锁保护进程状态、输入条件和全局 tick。
 * 原子指令仍提供互斥与内存顺序，便于按课程接口检查每进程锁的交接不变式。 */
#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"

/* 初始化时尚未有竞争，名字用于诊断；cpu 只在持锁期间指向当前 CPU。 */
void
initlock(struct spinlock *lock, const char *name)
{
  lock->locked = 0;
  lock->name = (char *)name;
  lock->cpu = 0;
}

/* 最外层保存原中断状态；内层获取更多锁只增加计数，避免过早重新开中断。 */
void
push_off(void)
{
  int enabled = intr_get();
  intr_off();
  struct cpu *cpu = mycpu();
  if (cpu->noff == 0)
    cpu->intena = enabled;
  cpu->noff++;
}

/* 只有最外层退出才恢复进入前的状态；调用数或中断状态错误属于内核锁协议故障。 */
void
pop_off(void)
{
  struct cpu *cpu = mycpu();
  if (intr_get() || cpu->noff < 1)
    panic("pop_off");
  cpu->noff--;
  if (cpu->noff == 0 && cpu->intena)
    intr_on();
}

/* 自旋之前屏蔽中断，防止中断处理器在同一 CPU 上争夺已被打断代码持有的锁。
 * 获取语义保证后续读写不会越过锁边界，cpu 字段用于识别错误的递归获取。 */
/* 【Lab4·自旋锁】多个 CPU/中断路径可能同时修改进程状态或 Cache 元数据，
 * 必须保证一段修改只有一个执行者。
 * 获取锁前关闭本核中断以避免同核重入；CAS 尝试取得锁，释放时恢复之前的中断状态。 */
void
acquire(struct spinlock *lock)
{
  push_off();
  if (holding(lock))
    panic("recursive lock");
  while (__atomic_exchange_n(&lock->locked, 1, __ATOMIC_ACQUIRE))
    ;
  lock->cpu = mycpu();
}

/* 先撤销持有者再发布解锁；释放语义保证临界区写入先于其他 CPU 的下一次获取。
 * 最后按嵌套计数恢复中断，调用方无权释放别的执行流持有的锁。 */
void
release(struct spinlock *lock)
{
  if (!holding(lock))
    panic("release unlocked");
  lock->cpu = 0;
  __atomic_store_n(&lock->locked, 0, __ATOMIC_RELEASE);
  pop_off();
}

/* sched 与调试路径在关中断状态下查询归属，避免把仅“已上锁”误作“由自己持有”。 */
int
holding(struct spinlock *lock)
{
  return lock->locked && lock->cpu == mycpu();
}
