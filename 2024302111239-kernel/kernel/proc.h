/* 进程管理的数据契约：trapframe/context 与两种汇编路径对齐，进程状态由各自的锁保护。
 * 单核验收仍使用每 CPU 调度上下文；更改 context 字段顺序前必须核对 swtch 偏移。 */
#ifndef LAB2_PROC_H
#define LAB2_PROC_H

#include "param.h"
#include "spinlock.h"

/* 创建从 UNUSED→USED→RUNNABLE，调度在 RUNNABLE/RUNNING 间切换，等待使用 SLEEPING。
 * 退出变为 ZOMBIE，直到父进程 wait 回收资源后才恢复 UNUSED，因此退出与释放是两个阶段。 */
enum procstate { UNUSED, USED, RUNNABLE, RUNNING, SLEEPING, ZOMBIE };

/* trapframe 保存 U 态被中断时的全部通用寄存器，并提供跳板切进内核所需的页表、栈和入口。
 * 前五项位于偏移 0～32，ra 从 40 起；字段位置由只读 trampoline.S 的 sd/ld 指令严格约束。 */
/* 【Lab2/4·Trapframe / 用户现场】进程可能在任意用户指令处被 ecall 或中断打断，
 * 返回时必须找回当时的寄存器。
 * 每个进程拥有独立 Trapframe，保存用户寄存器、用户 PC 和进入内核所需的栈、页表地址。 */
struct trapframe {
  uint64 kernel_satp, kernel_sp, kernel_trap, epc, kernel_hartid;
  uint64 ra, sp, gp, tp, t0, t1, t2, s0, s1;
  /* a0～a2 携带系统调用参数，a7 携带调用号，返回值重新写入 a0；epc 记录用户返回位置。
   * 保存区含调用者保存和被调用者保存寄存器，因为陷入可发生在用户代码的任意位置。 */
  uint64 a0, a1, a2, a3, a4, a5, a6, a7;
  uint64 s2, s3, s4, s5, s6, s7, s8, s9, s10, s11;
  uint64 t3, t4, t5, t6;
};

/* context 仅用于内核调度切换，保存 ra、sp 与 s0～s11 共 14 个寄存器。
 * swtch 是普通函数调用，调用者保存寄存器按 ABI 由调用方处理；用户完整现场另在 trapframe。 */
/* 【Lab4·Context / 内核现场】进程在内核里让出 CPU 后，
 * 下次必须从原来的内核调用位置继续运行。
 * swtch 只保存内核切换所需的 ra、sp、s0～s11；完整用户寄存器另由 Trapframe 保存。 */
struct context {
  uint64 ra, sp;
  uint64 s0, s1, s2, s3, s4, s5, s6, s7, s8, s9, s10, s11;
};

/* 调度器使用自己的 context 和栈；noff/intena 记住锁嵌套与切换前的中断状态。
 * rr_cursor 令同优先级进程从上次选中者之后扫描，避免低槽位反复抢占。 */
struct proc;
struct file;
struct inode;
struct cpu {
  struct context context;
  struct proc *proc;
  int noff, intena, rr_cursor;
};

/* 进程对象拥有用户页表、trapframe 和独立内核栈，用户物理页可以由 COW 共享并逐次释放引用。
 * parent 连接父子关系，chan 记录睡眠条件，context 使进程恢复到上次让出 CPU 的内核位置。 */
/* 【Lab4·PCB / proc】一个进程不只是 PID，
 * 还要保存状态、栈、页表、Trapframe 及打开的文件。
 * 调度器通过 PCB 判断能否运行，陷入与调度依赖它的执行现场，FD 则通过其中的 ofile[] 找文件。 */
struct proc {
  struct spinlock lock;
  enum procstate state;
  int pid, xstatus, killed;
  struct proc *parent;
  void *chan;
  pagetable_t pagetable;
  struct trapframe *trapframe;
  void *kstack;

  /* sz 是当前用户区的字节边界，可包含无用户权限的保护页；heap_start 是 sbrk 收缩时保护栈的下界。
   * exec 建立这两个值，fork 继承，sbrk 只改 sz，freeproc 清零；均由进程内核路径维护。 */
  uint64 sz, heap_start;
  struct context context;
  /* 文件表项在 fork 时共享引用，cwd 在创建时复制引用，exit 成对归还。 */
  /* 【Lab6·PCB.ofile / FD】FD 只是当前进程文件表的下标；
   * read(3) 必须查当前 PCB 的 ofile[3]，才能找到该进程打开的 struct file。 */
  struct file *ofile[NOFILE];
  struct inode *cwd;
  /* 每次用户态时钟中断累加 cpu_ticks，当前连续片长从调度器切入时重新计数。
   * setickets 保留用户设置，ID 9 把 1 解释为低优先级、较大值解释为高优先级。 */
  int cpu_ticks, last_slice_ticks, tickets;
  int base_priority, priority, wait_ticks;
  /* 当前进程生命周期中实际完成的 COW 页复制数；达到学号预算时告警一次，之后继续复制。 */
  uint64 cow_copies;
};

/* myproc 返回调度器设置的当前进程；procinit 建立首个 sh；sbrk 成功返回旧边界，失败返回全 1。
 * dump_request 可由 UART 登记请求，dump_poll 仅在有当前进程的内核上下文实际打印。 */
struct proc *myproc(void);
struct cpu *mycpu(void);
void procinit(void);
uint64 proc_sbrk(int n);
void proc_dump_request(void);
void proc_dump_poll(void);
/* 调度循环和 exit 按设计不返回；yield/sleep 通过 swtch 保存当前内核执行位置并交还调度器。
 * wakeup 只把匹配等待条件的进程设为可运行，实际何时运行仍由 scheduler 决定。 */
void scheduler(void) __attribute__((noreturn));
void proc_yield(void);
void proc_sleep(void *chan, struct spinlock *condition);
void proc_wakeup(void *chan);
void proc_account_user_tick(void);
void proc_age_runnable(void);
int proc_schedstat(int pid, int *cpu_ticks, int *slice_ticks);
int proc_setickets(int tickets);
/* 终止标志由进程锁保护；请求终止时还要唤醒睡眠进程，让它有机会检查标志并退出。 */
int proc_kill(int pid);
int proc_killed(struct proc *p);
void proc_setkilled(struct proc *p);
/* fork 共享用户页并以 COW 隔离后续写入，exec 替换旧空间，wait 等待并回收退出的子进程。
 * swtch(old,new) 的两个参数必须指向与汇编偏移一致的 context，切换后继续的是新 context 的 ra。 */
int proc_fork(void);
int proc_wait(int *status);
int proc_exec(struct proc *p, const char *name, char *const *argv, int argc);
void proc_exit(int status) __attribute__((noreturn));
void usertrapret(void) __attribute__((noreturn));
void swtch(struct context *old, struct context *new);

#endif
