/* S 态陷入分发：用户陷入经官方跳板切入，内核中断经 kernelvec 进入，二者使用不同现场保存路径。
 * 本文件根据 scause 区分系统调用、设备中断和非法访存，并为返回用户态准备控制寄存器与跳板参数。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

/* 汇编标号是链接后的地址：trampoline 是页起点，uservec/userret 是页内入口。
 * 用“高地址公共映射+入口相对偏移”计算跳板 VA，使切换用户/内核页表时仍可连续取指。 */
extern char trampoline[], uservec[], userret[];
extern void kernelvec(void);
extern void syscall(void);
/* tickslock 同时保护休眠条件与全局 tick 计数；时钟唤醒按“条件锁→进程锁”顺序执行。 */
static struct spinlock tickslock;
static uint64 ticks;

/* scause 最高位置 1 表示中断，低位 9/5 分别为 S 态外部/时钟中断；返回 1/2 供上层区分。
 * 返回 0 表示不属于已处理设备事件，由调用方决定将用户进程终止还是报告内核异常。 */
/* 【Lab2·devintr / 外部中断】时钟到期或 UART、
 * 磁盘设备完成工作时，CPU 会向内核报告中断原因。
 * 先看 scause 区分时钟和外部中断，再取设备号并调用对应驱动，处理完成后确认中断。 */
static int
devintr(void)
{
  uint64 cause = r_scause();

  if (cause == ((1ULL << 63) | 9)) {
    /* 读 PLIC claim 领取中断号，UART 中断交给 uartintr 取字符；处理完将同一 IRQ 写回完成寄存器。
     * 领取与完成配对，控制器才能继续投递该设备的后续事件，volatile 保证真实硬件访存。 */
    volatile uint32 *claim = (volatile uint32 *)PLIC_SCLAIM(0);
    int irq = *claim;
    if (irq == UART0_IRQ)
      uartintr();
    else if (irq == VIRTIO0_IRQ)
      virtio_disk_intr();
    if (irq)
      *claim = irq;
    return 1;
  }
  if (cause == ((1ULL << 63) | 5)) {
    /* 时钟到期后重新设置比较值，时间间隔读取 LAB2_TICK；返回专用标识 2，使用户陷入路径可触发让出。
     * 这里访问时间 CSR 而非 CLINT MMIO，因此内核页表无需为本时钟路径额外映射 CLINT。 */
    w_stimecmp(r_time() + 1000000ULL * LAB2_TICK);
    acquire(&tickslock);
    ticks++;
    proc_wakeup(&ticks);
    release(&tickslock);
    proc_age_runnable();
    return 2;
  }
  return 0;
}

/* 初始化内核向量和 UART 外部中断路由，再在 sie 中开放外部/时钟中断来源。
 * 来源使能与 sstatus 的总开关分开；实际全局开关随调度、临界区和 sret 返回控制。 */
void
trapinit(void)
{
  volatile uint32 *priority = (volatile uint32 *)(PLIC + UART0_IRQ * 4);
  volatile uint32 *enable = (volatile uint32 *)PLIC_SENABLE(0);

  initlock(&tickslock, "ticks");
  w_stvec((uint64)kernelvec);
  *priority = 1;
  *(volatile uint32 *)(PLIC + VIRTIO0_IRQ * 4) = 1;
  *enable |= (1 << UART0_IRQ) | (1 << VIRTIO0_IRQ);
  w_sie(r_sie() | SIE_SEIE | SIE_STIE);
}

/* pause(n) 在 tickslock 下读起点并睡眠，时钟中断在同一锁下递增和唤醒。
 * 休眠会暂时交出条件锁，恢复后重新检查计数；n=0 直接完成，负数返回参数错误。 */
int
tick_sleep(int count)
{
  if (count < 0)
    return -1;
  if (count == 0)
    return 0;
  acquire(&tickslock);
  uint64 start = ticks;
  while (ticks - start < (uint64)count) {
    if (proc_killed(myproc())) {
      release(&tickslock);
      return -1;
    }
    proc_sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

/* 用户陷入后第一步切 stvec 到 kernelvec，防止内核执行期间再次中断时错误覆盖用户 trapframe。
 * 先保存用户 sepc，再分流 ecall、设备和非法访存；完成后检查终止标记并准备返回当前用户现场。 */
/* 【Lab2·usertrap / scause / sepc】用户执行 ecall 或发生中断、
 * 异常后，uservec 已保存寄存器，内核在这里决定怎么办。
 * 先保存用户 PC，再检查 scause：系统调用走 syscall，COW 写缺页走修复函数，设备中断走驱动处理。
 * 只有 ecall 需要把返回地址加 4；写缺页修好后必须重试原来的写指令。 */
void
usertrap(void)
{
  w_stvec((uint64)kernelvec);
  struct proc *p = myproc();
  int interrupt;
  p->trapframe->epc = r_sepc();
  /* U 态 ecall 的原因码为 8，sepc 指向 ecall 本身，因此系统调用只在这里将 epc 加 4。
   * 现场已保存且向量已切好后才打开中断，让可能阻塞的系统调用执行期间设备仍能响应。 */
  if (r_scause() == 8) {
    p->trapframe->epc += 4;
    intr_on();
    syscall();
  } else if (r_scause() == 15) {
    /* 写缺页仅对有效用户 COW 页恢复或复制；代码页、保护页和资源耗尽仍结束当前进程。
     * 参数 0 在已有终止标志时跳过复制，参数 1 先处理当前缺页，再由末尾统一检查退出。 */
#if LAB5_KILL_SEMANTICS == 0
    if (proc_killed(p))
      proc_exit(-1);
#endif
    if (cow_alloc(p->pagetable, r_stval()) < 0) {
      kprintf("lab3: user trap pid=%d cause=%lx va=%lx\n", p->pid, r_scause(), r_stval());
      proc_setkilled(p);
    }
  /* 非 ecall 先交设备分发，未识别的用户异常打印原因/地址并标记 killed，结束用户进程而保留内核运行。
   * 时钟事件可 yield 让其他就绪进程运行；时钟和外设返回保留原 epc，不套用系统调用的加 4。 */
  } else if ((interrupt = devintr()) == 0) {
    kprintf("lab3: user trap pid=%d cause=%lx va=%lx\n", p->pid, r_scause(), r_stval());
    proc_setkilled(p);
  } else if (interrupt == 2) {
    proc_account_user_tick();
    proc_yield();
  }
  /* 异常进程在返回用户态前退出，正常进程可在当前内核上下文处理 Control+P 的观测请求。
   * 最后统一走 usertrapret，避免各分支遗漏页表、向量或权限状态的恢复步骤。 */
  if (proc_killed(p))
    proc_exit(-1);
  proc_dump_poll();
  usertrapret();
}

/* 内核中断保存在 kernelvec 申请的内核栈帧中，此处另存 sepc/sstatus，处理设备后原样恢复。
 * 内核代码的非设备异常意味着内部故障，打印并停住以保留现场；这里不把内核故障当用户错误返回。 */
void
kerneltrap(void)
{
  uint64 epc = r_sepc();
  uint64 status = r_sstatus();

  if (devintr() == 0) {
    kprintf("lab2: kernel trap cause=%lx va=%lx\n", r_scause(), r_stval());
    for (;;)
      ;
  }
  w_sepc(epc);
  w_sstatus(status);
}

/* 准备从 S 态返回 U 态：关闭中断、指定下次 uservec 向量，填入该进程专属的内核返回环境。
 * 设置 sepc 与 sstatus 后经同址跳板切换 satp；内核 C 代码不能在失去自身映射后继续顺序执行。 */
/* 【Lab2·usertrapret / sstatus / sepc】系统调用或中断处理完之后，
 * 还不能直接返回用户程序，因为返回环境需要重新设置。
 * 先写好下一次陷入入口、用户返回 PC 和特权级状态，再进入 trampoline 的 userret 恢复寄存器并 sret。 */
void
usertrapret(void)
{
  struct proc *p = myproc();
  uint64 status;
  uint64 entry = TRAMPOLINE + ((uint64)uservec - (uint64)trampoline);
  uint64 ret = TRAMPOLINE + ((uint64)userret - (uint64)trampoline);

  /* 先关闭中断再把 stvec 指向用户入口，避免尚在内核栈/页表上执行时走入用户陷入保存流程。
   * kernel_sp 使用当前进程自己的栈顶，kernel_satp/trap/hartid 供下次跳板切回内核时恢复环境。 */
  intr_off();
  w_stvec(entry);
  p->trapframe->kernel_satp = vmsatp(vmkernel_table());
  p->trapframe->kernel_sp = (uint64)p->kstack + PGSIZE;
  p->trapframe->kernel_trap = (uint64)usertrap;
  p->trapframe->kernel_hartid = 0;
  status = r_sstatus();
  /* 清 SPP 让 sret 返回 U 态，置 SPIE 让返回后的中断开启，sepc 指向保存的用户继续执行位置。
   * 最后调用高地址 userret，汇编负责 fence.i、切页表、恢复寄存器并 sret；函数参数是用户 satp。 */
  status &= ~SSTATUS_SPP;
  status |= SSTATUS_SPIE;
  w_sstatus(status);
  w_sepc(p->trapframe->epc);
  ((void (*)(uint64))ret)(vmsatp(p->pagetable));
  for (;;)
    ;
}
