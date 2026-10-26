/* 自旋锁接口：短临界区用原子交换互斥，并记录持有它的 CPU 供 sched 检查。
 * 每次获取都成对屏蔽本核中断；条件等待须交给进程休眠，不能持锁空转等待事件。 */
#ifndef KERNEL_SPINLOCK_H
#define KERNEL_SPINLOCK_H

struct cpu;
struct spinlock {
  volatile unsigned int locked;
  const char *name;
  struct cpu *owner;
};

void initlock(struct spinlock *lock, const char *name);
void acquire(struct spinlock *lock);
void release(struct spinlock *lock);
int holding(struct spinlock *lock);
void push_off(void);
void pop_off(void);

#endif
