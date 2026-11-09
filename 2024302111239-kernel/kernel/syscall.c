/* 系统调用 ABI 与参数边界：从当前 trapframe 读取 a7 调用号及 a0～a2 参数，再把结果写回 a0。
 * 用户地址始终作为数值交给受控拷贝；非法参数或未实现调用返回 -1，避免让用户错误破坏内核。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "syscall.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

/* write 使用固定小块的内核栈缓冲，限制一次 copyin 的暂存量，避免按用户请求大小申请内核栈。 */
#define WRITE_CHUNK 128

/* 用户桩在执行 ecall 前已把参数放入 a0～a2，跳板将其保存到 trapframe，内核从这里按序取值。
 * 这是当前课程三参数 ABI 的原始 64 位读取，后续按参数含义解释为整数或用户虚拟地址。 */
static uint64
argraw(int index)
{
  struct trapframe *tf = myproc()->trapframe;
  switch (index) {
  case 0: return tf->a0;
  case 1: return tf->a1;
  case 2: return tf->a2;
  default: return 0;
  }
}

/* 把原始寄存器值解释为系统调用约定的 int；调用者继续检查负数、描述符和长度是否合法。 */
static int
argint(int index)
{
  return (int)argraw(index);
}

/* 保留完整地址宽度，返回用户虚拟地址数值；取得参数本身并不证明该地址可被内核访问。 */
static uint64
argaddr(int index)
{
  return argraw(index);
}

/* 用当前进程页表将用户字符串复制到内核缓冲，长度受 max 限制，并要求遇到零终止符。
 * 程序名即使跨页，也由 copyinstr 在每页核对用户读取权限，后续只处理这份内核副本。 */
static int
argstr(int index, char *dst, uint64 max)
{
  return copyinstr(myproc()->pagetable, dst, argaddr(index), max);
}

/* 从标准输入读入用户缓冲，成功返回实际字节数，空缓冲阻塞等待；先验证全范围可写再消费输入。
 * 单字节保持字符流交付，多字节读到换行或读满，兼容 Shell 逐字编辑与 bufstorm 整行读取。 */
static int
sys_read(void)
{
  uint64 addr = argaddr(1);
  int count = argint(2);
  struct proc *p = myproc();
  int used = 0;

  /* 先校验描述符与长度；零长度直接成功，正长度先核对字节边界，再逐页验证 U/W。
   * 用 count>sz-addr 避免地址加法溢出；权限不足时保持输入队列原样，交给用户一个可处理的 -1。 */
  if (argint(0) != 0 || count < 0)
    return -1;
  if (count == 0)
    return 0;
  if (addr >= p->sz || (uint64)count > p->sz - addr)
    return -1;
  if (vmcheck(p->pagetable, addr, count, 1) < 0)
    return -1;

  /* consolegetc 负责等待字节，copyout 负责按用户页表写回；内核不直接解引用 addr。
   * 多字节读遇退格只撤销本次有效长度，单字节退格留给用户态 Shell 钩子处理。 */
  while (used < count) {
    int c = consolegetc(1);
    char ch;
    if (c < 0)
      break;
    if (count > 1 && (c == '\b' || c == '\x7f')) {
      if (used > 0)
        used--;
      continue;
    }
    ch = (char)c;
    if (copyout(p->pagetable, addr + used, &ch, 1) < 0)
      return -1;
    used++;
    if (ch == '\n')
      break;
  }
  return used;
}

/* 仅接受 stdout/stderr，把合法用户缓冲分块 copyin 到内核，再通过 consoleputc 输出，成功返回 count。
 * 先检查全范围可读，防止前页已输出、后页才发现非法地址；每块复制时仍保持页边界与权限检查。 */
static int
sys_write(void)
{
  uint64 addr = argaddr(1);
  int count = argint(2);
  struct proc *p = myproc();

  if ((argint(0) != 1 && argint(0) != 2) || count < 0)
    return -1;
  if (count == 0)
    return 0;
  if (addr >= p->sz || (uint64)count > p->sz - addr)
    return -1;
  if (vmcheck(p->pagetable, addr, count, 0) < 0)
    return -1;
  /* 将用户数据复制到自己的小缓冲后再访问 UART；相邻用户虚拟页可以对应不连续物理页。
   * 循环只推进已输出的 n 个字节，最后返回用户请求的总数，不把内核缓冲地址暴露给用户。 */
  char buffer[WRITE_CHUNK];
  for (int used = 0; used < count;) {
    int n = count - used;
    if (n > sizeof(buffer))
      n = sizeof(buffer);
    if (copyin(p->pagetable, buffer, addr + used, n) < 0)
      return -1;
    for (int i = 0; i < n; i++)
      consoleputc(buffer[i]);
    used += n;
  }
  return count;
}

/* 先把程序名、用户指针数组和参数字符串复制到内核，再请求进程模块装配新映像。
 * 一页临时缓冲同时保存指针与字符串，避免在 4 KB 内核栈上放入 MAXARG 个大字符串。 */
static int
sys_exec(void)
{
  char name[MAXPATH];
  if (argstr(0, name, sizeof(name)) < 0)
    return -1;
  struct proc *p = myproc();
  uint64 user_argv = argaddr(1);
  char *page = kalloc();
  if (!page)
    return -1;
  char **argv = (char **)page;
  uint64 used = (MAXARG + 1UL) * sizeof(char *);
  int argc = 0, result = -1;

  /* 空 argv 保留此前内嵌程序的调用方式；非空数组必须在 MAXARG 范围内遇到零指针。
   * 每次先读取用户指针，再把字符串复制进同一内核页，任何越界都只释放临时页。 */
  if (user_argv) {
    if (user_argv >= MAXVA)
      goto done;
    for (; argc < MAXARG; argc++) {
      uint64 user_string;
      if (copyin(p->pagetable, &user_string,
                 user_argv + (uint64)argc * sizeof(uint64), sizeof(uint64)) < 0)
        goto done;
      if (user_string == 0)
        break;
      if (used >= PGSIZE ||
          copyinstr(p->pagetable, page + used, user_string, PGSIZE - used) < 0)
        goto done;
      argv[argc] = page + used;
      while (page[used++])
        ;
    }
    if (argc == MAXARG)
      goto done;
  }
  argv[argc] = 0;
  result = proc_exec(p, name, argv, argc);
done:
  kfree(page);
  return result;
}

/* 先检查用户退出状态地址可写，再用内核局部变量等待并回收子进程，最后经 copyout 写回。
 * 地址为 0 表示用户不需要退出状态；预先验证可避免先回收成功、随后才因非法用户地址失败。 */
static int
sys_wait(void)
{
  uint64 va = argaddr(0);
  int status, pid;

  if (va && vmcheck(myproc()->pagetable, va, sizeof(status), 1) < 0)
    return -1;
  pid = proc_wait(va ? &status : 0);
  if (pid > 0 && va && copyout(myproc()->pagetable, va, &status, sizeof(status)) < 0)
    return -1;
  return pid;
}

/* 先逐页验证两处用户输出地址，再从进程模块取得同一时刻的统计快照。
 * 进程锁只保护读取；解锁后 copyout，避免用户页表操作进入进程自旋锁临界区。 */
static int
sys_schedstat(void)
{
  struct proc *self = myproc();
  uint64 cpu_va = argaddr(1), slice_va = argaddr(2);
  int cpu_ticks, slice_ticks;

  if (vmcheck(self->pagetable, cpu_va, sizeof(int), 1) < 0 ||
      vmcheck(self->pagetable, slice_va, sizeof(int), 1) < 0 ||
      proc_schedstat(argint(0), &cpu_ticks, &slice_ticks) < 0)
    return -1;
  if (copyout(self->pagetable, cpu_va, &cpu_ticks, sizeof(cpu_ticks)) < 0 ||
      copyout(self->pagetable, slice_va, &slice_ticks, sizeof(slice_ticks)) < 0)
    return -1;
  return 0;
}

/* pmc 只暴露已完成的 COW 复制数和当前共享物理页数；其他选择值返回用户可处理的错误。 */
static uint64
sys_pmc(void)
{
  int which = argint(0);
  if (which == 0)
    return kcow_copy_count();
  if (which == 1)
    return kshared_count();
  return (uint64)-1;
}

/* 分发号来自 a7，正常/错误结果统一写回 a0；初始设为 -1，使未知或尚未实现的编号自然返回错误。
 * 返回类型保留完整 64 位，可承载 sbrk 的旧堆地址；exit 按约定直接结束进程，不走普通返回路径。 */
void
syscall(void)
{
  struct proc *p = myproc();
  uint64 result = (uint64)-1;

  /* 这里可现场定位全部已接通的调用：进程操作交给 proc，串口读写走检查与受控拷贝，sbrk 管理堆。
   * 系统调用分发只组织接口，页面所有权、进程状态和设备寄存器仍由各自模块维护。 */
  switch (p->trapframe->a7) {
  case SYS_fork: result = proc_fork(); break;
  case SYS_exit: proc_exit(argint(0));
  case SYS_wait: result = sys_wait(); break;
  case SYS_read: result = sys_read(); break;
  case SYS_kill: result = proc_kill(argint(0)); break;
  case SYS_exec: result = sys_exec(); break;
  case SYS_getpid: result = p->pid; break;
  case SYS_sbrk: result = proc_sbrk(argint(0)); break;
  case SYS_write: result = sys_write(); break;
  case SYS_pause: result = tick_sleep(argint(0)); break;
  case SYS_schedstat: result = sys_schedstat(); break;
  case SYS_time_rdtime: result = r_time(); break;
  case SYS_setickets: result = proc_setickets(argint(0)); break;
  case SYS_pmc: result = sys_pmc(); break;
  default: break;
  }
  p->trapframe->a0 = result;
}
