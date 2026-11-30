/* 进程生命周期、调度与地址空间装配：每个进程独占页表、trapframe 和内核栈，用户页可按 COW 共享。
 * 每进程锁保护状态与统计，wait_lock 保护亲子关系；调度器与进程在 swtch 两端交接进程锁。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"
#include "fs.h"
#include "file.h"
#include "elf.h"

/* 固定进程表中每个槽独立持锁；CPU 结构保存调度器现场，当前进程仅由本 CPU 维护。
 * wait_lock 串行化 parent/ZOMBIE 交接，pid_lock 保护编号；首个 sh 接管孤儿进程。 */
static struct proc procs[NPROC];
static struct cpu cpus[NCPU];
static struct spinlock wait_lock, pid_lock;
static int nextpid = 1;
static struct proc *initproc;

static int dump_pending;

/* 编译期核对 trapframe 的关键偏移，偏移错误会让官方汇编把寄存器存进错误字段。
 * 条件不满足会形成非法数组长度，直接阻止编译，避免等到运行时才出现难定位的现场损坏。 */
typedef char trapframe_a0_offset[__builtin_offsetof(struct trapframe, a0) == 112 ? 1 : -1];
typedef char trapframe_t6_offset[__builtin_offsetof(struct trapframe, t6) == 280 ? 1 : -1];

/* 先按用户区大小解除低地址映射并归还叶子页，再销毁根与中间表，guard 空洞由 vmunmap 跳过。
 * 高地址 trapframe 的物理页由进程单独释放，公共跳板始终保留，避免把共享或特殊页面重复回收。 */
static void
free_user_pages(pagetable_t table, uint64 sz)
{
  if (table == 0)
    return;
  vmunmap(table, 0, PGROUNDUP(sz), 1);
  vmfree(table);
}

/* 调用方已把槽保留为 USED 且不持有锁，先归还内存，再在本进程锁下发布 UNUSED。
 * 锁本身不清零，下一轮 allocproc 可以安全复用；其他进程直到最后一步都看不到空槽。 */
static void
freeproc(struct proc *p)
{
  free_user_pages(p->pagetable, p->sz);
  if (p->trapframe)
    kfree(p->trapframe);
  if (p->kstack)
    kfree(p->kstack);
  p->pagetable = 0;
  p->trapframe = 0;
  p->kstack = 0;
  p->sz = 0;
  p->heap_start = 0;
  p->parent = 0;
  p->chan = 0;
  p->pid = p->xstatus = p->killed = 0;
  p->cpu_ticks = p->last_slice_ticks = p->tickets = 0;
  p->base_priority = p->priority = p->wait_ticks = 0;
  p->cow_copies = 0;
  acquire(&p->lock);
  p->state = UNUSED;
  release(&p->lock);
}

/* 新进程第一次被调度时从这里开始，直接进入用户态返回准备流程。
 * 后续调度恢复的是它上次 swtch 的返回位置，只有初次 context.ra 被设置为本函数。 */
static void
forkret(void)
{
  struct proc *p = myproc();
  release(&p->lock);
  if (p == initproc) {
    /* 此时已有进程上下文和中断，磁盘读取可以安全睡眠并由完成中断唤醒。 */
    intr_on();
#ifdef LAB6_SELFTEST
    bio_selftest();
#endif
    fsinit(ROOTDEV);
#ifdef LAB6_SELFTEST
    log_selftest();
#endif
    p->cwd = namei("/");
    struct file *input = filealloc();
    struct file *output = filealloc();
    if (!p->cwd || !input || !output)
      panic("init: file setup");
    input->type = FD_DEVICE;
    input->major = CONSOLE;
    input->readable = 1;
    input->writable = 0;
    input->ip = 0;
    output->type = FD_DEVICE;
    output->major = CONSOLE;
    output->readable = 0;
    output->writable = 1;
    output->ip = 0;
    p->ofile[0] = input;
    p->ofile[1] = output;
    p->ofile[2] = filedup(output);
#ifdef LAB3_SELFTEST
    memtest();
#endif
    char *argv[] = {"sh", 0};
    if (proc_exec(p, "/sh", argv, 1) < 0)
      panic("init: exec /sh");
    dump_pagetable(p->pagetable);
  }
  usertrapret();
}

/* 从 UNUSED 槽创建最小进程：分配 PID、独立内核栈和 trapframe，再建立含特殊高地址页的用户表。
 * 此时仅为 USED，尚未具备可运行的用户映像；任一资源失败都交给 freeproc 统一回收。 */
static struct proc *
allocproc(void)
{
  struct proc *p = 0;

  for (int i = 0; i < NPROC; i++) {
    acquire(&procs[i].lock);
    if (procs[i].state == UNUSED) {
      procs[i].state = USED;
      p = &procs[i];
      release(&procs[i].lock);
      break;
    }
    release(&procs[i].lock);
  }
  if (p == 0)
    return 0;

  /* USED 槽只有创建者能装配；只清资源与 context，保留已经初始化的进程锁。
   * PID 在独立锁下领取，失败回收时直到最后才把槽重新发布为 UNUSED。 */
  acquire(&pid_lock);
  p->pid = nextpid++;
  release(&pid_lock);
  p->parent = 0;
  p->chan = 0;
  p->killed = p->xstatus = 0;
  p->sz = p->heap_start = 0;
  p->cpu_ticks = p->last_slice_ticks = p->wait_ticks = 0;
  p->cow_copies = 0;
  p->cwd = 0;
  for (int i = 0; i < NOFILE; i++)
    p->ofile[i] = 0;
  p->tickets = 7 + COURSE_SID % 13;
  p->base_priority = p->priority = 1;
  for (uint64 i = 0; i < sizeof(p->context); i++)
    ((char *)&p->context)[i] = 0;
  p->kstack = kalloc();
  p->trapframe = (struct trapframe *)kalloc();
  if (p->kstack == 0 || p->trapframe == 0)
    goto fail;
  p->pagetable = vmuser((uint64)p->trapframe);
  if (p->pagetable == 0)
    goto fail;
  /* 首次恢复 context 时，swtch 会按这两个值建立控制流：sp 指向新内核栈顶，ra 指向 forkret。
   * 这为“尚未执行过 swtch 的新进程”人工构造一个有效的首次返回现场。 */
  p->context.ra = (uint64)forkret;
  p->context.sp = (uint64)p->kstack + PGSIZE;
  return p;

fail:
  freeproc(p);
  return 0;
}

/* 每个 ELF 段写入已经映射的物理页，代码页即使为只读也能由内核装载。 */
static int
load_segment(pagetable_t table, struct inode *ip, struct proghdr *ph)
{
  for (uint64 off = 0; off < ph->filesz;) {
    uint64 va = ph->vaddr + off;
    pte_t *pte = vmwalk(table, va);
    if (!pte || !(*pte & PTE_V))
      return -1;
    uint64 count = ph->filesz - off;
    if (count > PGSIZE)
      count = PGSIZE;
    if (readi(ip, 0, PTE2PA(*pte), ph->off + off, count) != count)
      return -1;
    off += count;
  }
  return 0;
}

/* 顺序核对 ELF 程序段并记录已映射的大小，调用者据此回收任意失败阶段的页面。 */
static int
load_elf(pagetable_t table, struct inode *ip, struct elfhdr *elf, uint64 *size)
{
  for (uint i = 0; i < elf->phnum; i++) {
    struct proghdr ph;
    uint64 off = elf->phoff + i * sizeof(ph);
    if (readi(ip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
      return -1;
    if (ph.type != ELF_PROG_LOAD || ph.memsz == 0)
      continue;
    uint64 limit = TRAPFRAME - (LAB3_GUARD_PAGES + USERSTACK) * PGSIZE;
    if (ph.memsz < ph.filesz || ph.vaddr % PGSIZE || ph.vaddr < PGROUNDUP(*size) ||
        ph.vaddr >= limit || ph.memsz > limit - ph.vaddr ||
        ph.off > ip->size || ph.filesz > ip->size - ph.off)
      return -1;
    int flags = PTE_U;
    if (ph.flags & ELF_PROG_FLAG_READ)
      flags |= PTE_R;
    if (ph.flags & ELF_PROG_FLAG_WRITE)
      flags |= PTE_R | PTE_W;
    if (ph.flags & ELF_PROG_FLAG_EXEC)
      flags |= PTE_X;
    if (!(flags & (PTE_R | PTE_X)) ||
        vmalloc(table, *size, ph.vaddr + ph.memsz, flags) < 0)
      return -1;
    *size = ph.vaddr + ph.memsz;
    if (load_segment(table, ip, &ph) < 0)
      return -1;
  }
  pte_t *entry = elf->entry < *size ? vmwalk(table, elf->entry) : 0;
  return entry && (*entry & PTE_V) && (*entry & PTE_X) ? 0 : -1;
}

/* 从栈顶向下放置参数字符串和以零结尾的指针数组；每个字符串及最终 argv 地址按 16 字节对齐。
 * 写入目标是尚未提交的新页表，任何空间不足或复制失败都交由调用方销毁整个新空间。 */
static int
build_user_stack(pagetable_t table, uint64 top, char *const *argv, int argc,
                 uint64 *result)
{
  uint64 pointers[MAXARG + 1], bottom = top - USERSTACK * PGSIZE, sp = top;
  if (argc < 0 || argc > MAXARG || (argc && argv == 0))
    return -1;
  for (int i = 0; i < argc; i++) {
    uint64 length = 1;
    while (argv[i][length - 1])
      length++;
    if (length > sp - bottom)
      return -1;
    sp = (sp - length) & ~15UL;
    if (sp < bottom || copyout(table, sp, argv[i], length) < 0)
      return -1;
    pointers[i] = sp;
  }
  /* 哨兵紧跟最后一个参数指针，对齐填充留在指针数组与字符串区之间。 */
  pointers[argc] = 0;
  uint64 bytes = (argc + 1UL) * sizeof(uint64);
  if (bytes > sp - bottom)
    return -1;
  sp = (sp - bytes) & ~15UL;
  if (sp < bottom || copyout(table, sp, pointers, bytes) < 0)
    return -1;
  *result = sp;
  return 0;
}

/* 磁盘 ELF 先加载到临时页表，文件、事务、页表和用户栈全部就绪后才替换旧映像。 */
int
proc_exec(struct proc *p, const char *name, char *const *argv, int argc)
{
  struct inode *ip = 0;
  pagetable_t next = 0;
  uint64 size = 0, heap, sp;
  struct elfhdr elf;
  begin_op();
  ip = namei((char *)name);
  if (!ip) {
    end_op();
    return -1;
  }
  ilock(ip);
  if (readi(ip, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf) ||
      elf.magic != ELF_MAGIC || elf.phentsize != sizeof(struct proghdr) ||
      elf.phoff > ip->size ||
      (uint64)elf.phnum * sizeof(struct proghdr) > ip->size - elf.phoff)
    goto bad;
  next = vmuser((uint64)p->trapframe);
  if (!next)
    goto bad;

  if (load_elf(next, ip, &elf, &size) < 0)
    goto bad;
  iunlockput(ip);
  end_op();
  ip = 0;

  /* 保护页映射为无用户权限，随后分配用户栈并沿用 Lab 5 的参数与 16 字节对齐规则。 */
  uint64 guard = PGROUNDUP(size);
  uint64 stack = guard + LAB3_GUARD_PAGES * PGSIZE;
  heap = stack + USERSTACK * PGSIZE;
  if (vmalloc(next, guard, stack, PTE_R | PTE_W) < 0)
    goto bad;
  size = stack;
  if (vmalloc(next, stack, heap, PTE_U | PTE_R | PTE_W) < 0)
    goto bad;
  size = heap;
  if (build_user_stack(next, heap, argv, argc, &sp) < 0)
    goto bad;

  /* 发布新页表与入口后释放旧空间，失败分支始终保持旧进程现场。 */
  pagetable_t old = p->pagetable;
  uint64 oldsize = p->sz;
  p->pagetable = next;
  p->sz = p->heap_start = heap;
  memset(p->trapframe, 0, sizeof(*p->trapframe));
  p->trapframe->epc = elf.entry;
  p->trapframe->sp = sp;
  p->trapframe->a0 = argc;
  p->trapframe->a1 = sp;
  free_user_pages(old, oldsize);
  return argc;
bad:
  if (next)
    free_user_pages(next, size);
  if (ip) {
    iunlockput(ip);
    end_op();
  }
  return -1;
}

/* 调整进程堆的字节边界：正数即时分配，负数回收完整多余页，零返回当前边界；成功返回旧边界。
 * 申请失败保持 sz 原值；负数先转 long 再取反，避免最小 int 取绝对值溢出，收缩以 heap_start 为下界。 */
uint64
proc_sbrk(int n)
{
  struct proc *p = myproc();
  uint64 old = p->sz;
  if (n > 0) {
    if ((uint64)n > TRAPFRAME - old ||
        vmalloc(p->pagetable, old, old + n, PTE_U | PTE_R | PTE_W) < 0)
      return (uint64)-1;
    p->sz = old + n;
  /* 增长只有在 vmalloc 整段成功后才写 sz；错误已由内存层回滚，所以旧地址空间继续可用。
   * 收缩使用向上取整的两端计算整页区间，保留仍含有效字节的末页，避免把用户栈或旧数据提前释放。 */
  } else if (n < 0) {
    uint64 amount = (uint64)(-(long)n);
    if (amount > old - p->heap_start)
      return (uint64)-1;
    uint64 end = old - amount;
    vmunmap(p->pagetable, PGROUNDUP(end), PGROUNDUP(old) - PGROUNDUP(end), 1);
    p->sz = end;
  }
  return old;
}

/* UART 中断只把请求位置 1，快速返回设备处理；实际页表遍历与串口长输出由进程上下文承担。 */
void
proc_dump_request(void)
{
  dump_pending = 1;
}

/* 短暂关闭中断取走请求，随后开放中断执行长输出，结束时恢复调用前的开关状态。
 * 只在 current 有效的进程路径调用，打印当前进程的真实页表与全局页计数；一次请求只消费一次。 */
void
proc_dump_poll(void)
{
  int enabled = intr_get();
  intr_off();
  if (dump_pending) {
    dump_pending = 0;
    intr_on();
    kprintf("MEMORY free=%lu managed=%lu pid=%d\n", kfreecount(), kpagecount(),
            myproc()->pid);
    dump_pagetable(myproc()->pagetable);
  }
  if (enabled)
    intr_on();
  else
    intr_off();
}

/* 根据内核 tp 寄存器定位本 CPU；启动代码只放行 hart 0，数组仍明确区分 CPU 私有现场。 */
struct cpu *
mycpu(void)
{
  uint64 id = r_tp();
  if (id >= NCPU)
    panic("bad hart id");
  return &cpus[id];
}

/* 返回调度器当前选中的进程，纯调度或启动上下文返回空指针。 */
struct proc *
myproc(void)
{
  return mycpu()->proc;
}

/* 初始化所有锁后创建首个 sh；页表 dump 发生在首条用户指令前。
 * 首进程的 RUNNABLE 状态只在本进程锁下发布，之后由调度器选中。 */
void
procinit(void)
{
  initlock(&wait_lock, "wait");
  initlock(&pid_lock, "pid");
  for (int i = 0; i < NPROC; i++)
    initlock(&procs[i].lock, "proc");
  for (int i = 0; i < NCPU; i++)
    cpus[i].rr_cursor = -1;
  struct proc *init = allocproc();
  if (init == 0) {
    kprintf("lab2: shell init failed\n");
    for (;;)
      ;
  }
  initproc = init;
  acquire(&init->lock);
  init->state = RUNNABLE;
  release(&init->lock);
}

/* 切出进程前确认只持有本进程锁、状态已经离开 RUNNING，且中断处于关闭状态。
 * intena 属于被挂起的内核执行流，保存后由 swtch 转到 CPU 独立的调度器栈。 */
static void
sched(void)
{
  struct proc *p = myproc();
  struct cpu *c = mycpu();
  if (!p || !holding(&p->lock) || c->noff != 1 ||
      p->state == RUNNING || intr_get())
    panic("sched invariant");
  int enabled = c->intena;
  swtch(&p->context, &c->context);
  c->intena = enabled;
}

/* 从轮转游标的下一槽开始扫描，记录当前最高优先级；同级首个候选自然轮转。
 * 返回的只是槽号，实际切换前仍需重取该槽锁并确认 RUNNABLE。 */
static int
pick_runnable(struct cpu *c)
{
  int best = -1, priority = -1;
  for (int step = 1; step <= NPROC; step++) {
    int i = (c->rr_cursor + step) % NPROC;
    struct proc *p = &procs[i];
    acquire(&p->lock);
    if (p->state == RUNNABLE && p->priority > priority) {
      best = i;
      priority = p->priority;
    }
    release(&p->lock);
  }
  return best;
}

/* CPU 在自身调度器栈上选进程；跨 swtch 持有被选进程锁，返回后再释放。
 * 每轮先开中断接收唤醒事件，空闲时以 wfi 等下一次中断，避免关中断空转。 */
void
scheduler(void)
{
  struct cpu *c = mycpu();
  c->proc = 0;
  for (;;) {
    intr_on();
    intr_off();
    int index = pick_runnable(c);
    if (index < 0) {
      intr_on();
      asm volatile("wfi");
      continue;
    }
    struct proc *p = &procs[index];
    acquire(&p->lock);
    if (p->state == RUNNABLE) {
      /* 分发前重置当前片长；低优先级进程通过老化升到高档后，运行一次便回到基础档。
       * 轮转游标在此推进，调度器返回时的状态由进程自身在 sched 前发布。 */
      p->last_slice_ticks = 0;
      p->wait_ticks = 0;
      p->priority = p->base_priority;
      p->state = RUNNING;
      c->rr_cursor = index;
      c->proc = p;
      swtch(&c->context, &p->context);
      c->proc = 0;
      c->intena = 0;
    }
    release(&p->lock);
  }
}

/* 主动或时钟抢占都把 RUNNING 改回 RUNNABLE，再由 sched 保存内核现场。
 * 从调度器再次选中本进程时，执行流回到 sched 后释放其唯一持有的进程锁。 */
void
proc_yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

/* 调用方持有条件锁进入；先取得进程锁再释放条件锁，消除检查与休眠之间的丢失唤醒窗口。
 * 醒来后恢复原条件锁，调用方还需重新检查条件，不能把一次唤醒当成条件已成立。 */
static void
sleep_on(void *chan, struct spinlock *condition, int interruptible)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  /* 终止请求若先于睡眠登记到达，保留条件锁直接返回，让调用方重新检查终止标志。 */
  if (interruptible && p->killed) {
    release(&p->lock);
    return;
  }
  release(condition);
  p->chan = chan;
  p->state = SLEEPING;
  sched();
  p->chan = 0;
  release(&p->lock);
  acquire(condition);
}

/* 串口与等待子进程允许终止请求打断，磁盘 I/O 和锁交接必须等条件成立后才能退出。 */
void
proc_sleep(void *chan, struct spinlock *condition)
{
  sleep_on(chan, condition, 1);
}

void
sleep(void *chan, struct spinlock *condition)
{
  sleep_on(chan, condition, 0);
}

void
wakeup(void *chan)
{
  proc_wakeup(chan);
}

/* 唤醒者持目标进程锁修改状态；跳过当前进程，避免退出路径已持自身锁时再次递归获取。
 * 中断处理器只发布 RUNNABLE，不直接切换栈，实际分发仍由调度器决定。 */
void
proc_wakeup(void *chan)
{
  struct proc *self = myproc();
  for (int i = 0; i < NPROC; i++) {
    struct proc *p = &procs[i];
    if (p == self)
      continue;
    acquire(&p->lock);
    if (p->state == SLEEPING && p->chan == chan)
      p->state = RUNNABLE;
    release(&p->lock);
  }
}

/* 用户态时钟中断才计入进程 CPU 时间；内核态中断只维护全局时钟，不抬高测试采样值。
 * 当前片长由调度器在每次分发前清零，离开 CPU 后仍保留最后完成的长度供查询。 */
void
proc_account_user_tick(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->cpu_ticks++;
  p->last_slice_ticks++;
  release(&p->lock);
}

/* ID 9 只对正在等待的低优先级进程计时；满 8 次时钟中断提升一级。
 * 提升只影响下次选取，进程真正运行一次后由调度器恢复基础优先级。 */
void
proc_age_runnable(void)
{
  for (int i = 0; i < NPROC; i++) {
    struct proc *p = &procs[i];
    acquire(&p->lock);
    if (p->state == RUNNABLE && p->base_priority == 0 && p->priority == 0 &&
        ++p->wait_ticks >= 8) {
      p->priority = 1;
      p->wait_ticks = 0;
    }
    release(&p->lock);
  }
}

/* 查存活进程的两项统计，在进程锁下只读出快照；用户地址复制留给系统调用层解锁后完成。
 * pid=-1 查询自身，已退出或仍在创建中的槽均不作为可观测目标。 */
int
proc_schedstat(int pid, int *cpu_ticks, int *slice_ticks)
{
  if (pid == -1)
    pid = myproc()->pid;
  if (pid < 1)
    return -1;
  for (int i = 0; i < NPROC; i++) {
    struct proc *p = &procs[i];
    acquire(&p->lock);
    if (p->pid == pid && (p->state == RUNNABLE || p->state == RUNNING ||
                          p->state == SLEEPING)) {
      *cpu_ticks = p->cpu_ticks;
      *slice_ticks = p->last_slice_ticks;
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

/* setickets 保存课程 ABI 数值；ID 9 用 1 表示基础低级、其他正数表示基础高级。
 * 进程当前正在运行，本次改变会在下次让出后参与选择，fork 子进程沿用父设置。 */
int
proc_setickets(int tickets)
{
  if (tickets < 1)
    return -1;
  struct proc *p = myproc();
  acquire(&p->lock);
  p->tickets = tickets;
  p->base_priority = p->priority = tickets > 1;
  p->wait_ticks = 0;
  release(&p->lock);
  return 0;
}

/* 读写终止标志均持目标进程锁；内核异常先登记标志，再由用户返回路径统一退出。 */
int
proc_killed(struct proc *p)
{
  acquire(&p->lock);
  int killed = p->killed;
  release(&p->lock);
  return killed;
}

void
proc_setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

/* 按 PID 请求进程退出；睡眠进程改为可运行，让它从原等待点恢复并检查终止标志。
 * 每次只持目标锁，找不到存活进程时返回 -1，保留普通无效参数的错误语义。 */
int
proc_kill(int pid)
{
  if (pid < 1)
    return -1;
  for (int i = 0; i < NPROC; i++) {
    struct proc *p = &procs[i];
    acquire(&p->lock);
    if (p->pid == pid && p->state != UNUSED && p->state != USED &&
        p->state != ZOMBIE) {
      p->killed = 1;
      if (p->state == SLEEPING)
        p->state = RUNNABLE;
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

/* 建立子进程独立页表和上下文，共享父进程的有效用户页并对可写页设置 COW 写保护。
 * 映射失败时清理子资源，父页表与引用数维持创建前状态。
 * 父返回子 PID，子返回 0，区别来自子 trapframe.a0；子进入 U 态前会重填自己的内核返回环境。 */
int
proc_fork(void)
{
  struct proc *parent = myproc();
  struct proc *child = allocproc();

  if (child == 0)
    return -1;
  child->sz = parent->sz;
  child->heap_start = parent->heap_start;
  if (vmclone(child->pagetable, parent->pagetable, parent->sz) < 0)
    goto fail;
  /* 用户寄存器从父现场复制，随后把子返回值改为 0；内核栈/context 已在 allocproc 中独立设置。
   * 复制得到的 kernel_sp 等跳板字段由子首次 usertrapret 重写，避免下一次陷入误用父栈。 */
  *child->trapframe = *parent->trapframe;
  child->trapframe->a0 = 0;
  /* 文件描述符共享打开文件及偏移，工作目录独立增加 inode 引用。 */
  for (int i = 0; i < NOFILE; i++)
    if (parent->ofile[i])
      child->ofile[i] = filedup(parent->ofile[i]);
  if (parent->cwd)
    child->cwd = idup(parent->cwd);
  child->tickets = parent->tickets;
  child->base_priority = child->priority = parent->base_priority;
  /* 父子关系先受 wait_lock 保护，再在子进程锁下发布 RUNNABLE；父进程 wait 不会漏看新子进程。
   * 统计从零开始，优先级/票数继承父进程的显式设置，之后子进程可自行 setickets。 */
  acquire(&wait_lock);
  acquire(&child->lock);
  child->parent = parent;
  child->state = RUNNABLE;
  release(&child->lock);
  release(&wait_lock);
  return child->pid;

fail:
  freeproc(child);
  return -1;
}

/* 只扫描自己的子进程：找到 ZOMBIE 才取退出状态并回收，尚有活子进程时睡眠等待通知。
 * 没有子进程返回 -1；status 是系统调用层提供的内核缓冲，用户地址验证和写回由 sys_wait 完成。 */
int
proc_wait(int *status)
{
  struct proc *parent = myproc();

  acquire(&wait_lock);
  for (;;) {
    /* 终止请求可唤醒等待子进程的父亲；退出前先释放关系锁，避免再次睡眠。 */
    if (proc_killed(parent)) {
      release(&wait_lock);
      return -1;
    }
    int found = 0;
    for (int i = 0; i < NPROC; i++) {
      struct proc *child = &procs[i];
      if (child->parent != parent)
        continue;
      found = 1;
      acquire(&child->lock);
      if (child->state == ZOMBIE) {
        int pid = child->pid;
        if (status)
          *status = child->xstatus;
        /* 在 wait_lock 与子锁下认领僵尸，再放开两把锁执行较长的页回收。
         * USED 阻止 allocproc 抢走槽；freeproc 最后发布 UNUSED，退出码只写给父亲一次。 */
        child->state = USED;
        child->parent = 0;
        release(&child->lock);
        release(&wait_lock);
        freeproc(child);
        return pid;
      }
      release(&child->lock);
    }
    if (!found) {
      release(&wait_lock);
      return -1;
    }
    /* sleep 先取得自己的进程锁再释放 wait_lock；exit 持 wait_lock 唤醒父亲。
     * 两端沿同一锁顺序交接，父亲醒来仍持 wait_lock 并重新扫描实际状态。 */
    proc_sleep(parent, &wait_lock);
  }
}

/* 记录退出状态并变为 ZOMBIE，唤醒父进程等待回收，再永久切离当前执行流。
 * 先把自己的子进程转交 initproc，已退出的孤儿也通知收养者；当前栈由父进程回收，退出时不自释放。 */
void
proc_exit(int status)
{
  struct proc *p = myproc();
  /* 关闭文件和工作目录可能等待磁盘，必须在取得进程关系自旋锁前完成。 */
  for (int i = 0; i < NOFILE; i++) {
    if (p->ofile[i]) {
      struct file *f = p->ofile[i];
      p->ofile[i] = 0;
      fileclose(f);
    }
  }
  if (p->cwd) {
    begin_op();
    iput(p->cwd);
    end_op();
    p->cwd = 0;
  }
  int wake_init = 0;
  acquire(&wait_lock);
  for (int i = 0; i < NPROC; i++) {
    struct proc *child = &procs[i];
    if (child == p)
      continue;
    acquire(&child->lock);
    if (child->parent == p) {
      child->parent = initproc;
      if (child->state == ZOMBIE)
        wake_init = 1;
    }
    release(&child->lock);
  }
  if (wake_init)
    proc_wakeup(initproc);
  if (p->parent)
    proc_wakeup(p->parent);
  /* 等待关系和唤醒在 wait_lock 下完成，随后只持自身锁发布 ZOMBIE 并切走。
   * c->proc 保留到调度器恢复，父亲稍后回收内核栈；当前执行流不能自释放。 */
  acquire(&p->lock);
  p->xstatus = status;
  p->state = ZOMBIE;
  release(&wait_lock);
  sched();
  panic("zombie resumed");
}
