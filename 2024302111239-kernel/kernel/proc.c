/* 进程生命周期与地址空间装配：每个进程独占用户页、根页表、trapframe 和内核栈，wait 最终回收。
 * 本轮为单 hart 内核，短暂中断屏蔽保护状态交接；用户现场与内核调度现场分别保存在不同结构中。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

/* procs 是固定进程表，current 只由调度器标记当前运行者，scheduler_context 保存调度器自己的内核现场。
 * initproc 指向首个 sh 并接管孤儿进程；dump_pending 由 UART 登记，实际遍历打印交给进程上下文。 */
static struct proc procs[NPROC];
static struct proc *current;
static struct context scheduler_context;
static int nextpid = 1;
static struct proc *initproc;

static int dump_pending;

/* 编译期核对 trapframe 的关键偏移，偏移错误会让官方汇编把寄存器存进错误字段。
 * 条件不满足会形成非法数组长度，直接阻止编译，避免等到运行时才出现难定位的现场损坏。 */
typedef char trapframe_a0_offset[__builtin_offsetof(struct trapframe, a0) == 112 ? 1 : -1];
typedef char trapframe_t6_offset[__builtin_offsetof(struct trapframe, t6) == 280 ? 1 : -1];

extern uint64 _uprog_table[];

/* 比较内核中已取得的程序名，允许 Shell 输入保留末尾换行或回车，但要求实际名字完整匹配。
 * 仅把终止符视为结束，避免把 hiExtra 错认成 hi；原命令缓冲保持原样。 */
static int
same_name(const char *name, const char *program)
{
  while (*name && *name != '\n' && *name != '\r' && *program) {
    if (*name++ != *program++)
      return 0;
  }
  return (*name == 0 || *name == '\n' || *name == '\r') && *program == 0;
}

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

/* 销毁一个已经由调用方独占处理的进程槽：收回用户空间、trapframe 与内核栈，再清空资源指针。
 * 最后设为 UNUSED，只有资源真正回收后该槽才能被 allocproc 再次使用；也覆盖创建中途失败的清理。 */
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
  p->state = UNUSED;
}

/* 新进程第一次被调度时从这里开始，直接进入用户态返回准备流程。
 * 后续调度恢复的是它上次 swtch 的返回位置，只有初次 context.ra 被设置为本函数。 */
static void
forkret(void)
{
  usertrapret();
}

/* 从 UNUSED 槽创建最小进程：分配 PID、独立内核栈和 trapframe，再建立含特殊高地址页的用户表。
 * 此时仅为 USED，尚未具备可运行的用户映像；任一资源失败都交给 freeproc 统一回收。 */
static struct proc *
allocproc(void)
{
  struct proc *p = 0;

  for (int i = 0; i < NPROC; i++)
    if (procs[i].state == UNUSED) {
      p = &procs[i];
      break;
    }
  if (p == 0)
    return 0;

  /* 复用槽前清除上一轮元数据，再设置 USED，保证错误清理只看到本次已经取得的资源。
   * 内核栈与 trapframe 均通过 kalloc 取独占页，页表中的 trapframe 映射指向本进程的物理页。 */
  for (uint64 i = 0; i < sizeof(*p); i++)
    ((char *)p)[i] = 0;
  p->state = USED;
  p->pid = nextpid++;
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

/* 并列表保存 ELF 真实入口、可写数据边界和含 BSS 的总大小，以 image 地址关联原课程程序表。
 * 这样原 _uprog_table 的起止地址/名字 ABI 保持原样，同时平铺镜像也能获得正确段权限。 */
struct image_layout {
  const uchar *image;
  uint64 entry, data, size;
};
extern const struct image_layout _uprog_layout[];

/* 先按名字查原内嵌表，再按镜像起始地址关联 ELF 布局，bytes 返回二进制实际占用长度。
 * 原表的每项后面紧跟镜像数据，下一项在本镜像 end 向上 8 字节对齐处，不能直接对 entry 加一。 */
static const struct image_layout *
find_image(const char *name, uint64 *bytes)
{
  uint64 *entry = _uprog_table;
  while (entry[0]) {
    if (same_name(name, (char *)(entry + 2))) {
      *bytes = entry[1] - entry[0];
      for (const struct image_layout *m = _uprog_layout; m->image; m++)
        if ((uint64)m->image == entry[0])
          return m;
      return 0;
    }
    entry = (uint64 *)((entry[1] + 7) & ~7UL);
  }
  return 0;
}

/* 在临时新页表中装配映像：代码/只读数据 RX，数据/BSS RW，之后留 guard 空洞，再放 RW 用户栈。
 * heap 返回栈顶之后的初始堆边界；成功交出完整新根表，失败销毁临时资源，原进程空间尚未改变。 */
static pagetable_t
load_image(struct proc *p, const struct image_layout *image, uint64 bytes,
           uint64 *heap)
{
  /* 映像总大小先按页取整，再跨过 LAB3_GUARD_PAGES 个未映射页作为保护区，之后才是用户栈。
   * BSS 计入 image->size，而文件实际字节数由 bytes 给出；两者不同部分依赖新页清零形成零初值。 */
  uint64 stack = PGROUNDUP(image->size) + LAB3_GUARD_PAGES * PGSIZE;
  pagetable_t table = vmuser((uint64)p->trapframe);

  *heap = stack + USERSTACK * PGSIZE;
  if (!table)
    return 0;
  for (uint64 va = 0; va < image->size; va += PGSIZE) {
    uchar *page = kalloc();
    if (!page)
      goto fail;
    /* 每页最多复制实际镜像剩余字节，目标是刚取得、尚未发布的内核物理页。
     * 写入完成后再建立 RX 或 RW 用户映射，装载代码无需绕过运行期 copyout 的写权限检查。 */
    uint64 n = va < bytes ? bytes - va : 0;
    if (n > PGSIZE)
      n = PGSIZE;

    for (uint64 i = 0; i < n; i++)
      page[i] = image->image[va + i];
    int flags = PTE_U | PTE_R | (va < image->data ? PTE_X : PTE_W);
    if (vmmap(table, va, (uint64)page, PGSIZE, flags) < 0) {
      kfree(page);
      goto fail;
    }
  }
  /* 栈即时申请为可读写用户页，guard 区保持无映射且不占物理页。
   * 无论映像还是栈阶段失败，统一释放本次临时用户区和页表，trapframe 的物理所有权仍归进程。 */
  if (vmalloc(table, stack, *heap, PTE_U | PTE_R | PTE_W) < 0)
    goto fail;
  return table;
fail:
  free_user_pages(table, *heap);
  return 0;
}

/* exec 替换当前程序而保留进程身份：先核对映像布局并建立完整新空间，再一次性交换根表和边界。
 * 所有申请在提交前完成；返回 -1 时旧空间和用户现场继续有效，成功后旧空间才被销毁。 */
int
proc_exec(struct proc *p, const char *name)
{
  uint64 bytes, heap;
  const struct image_layout *image = find_image(name, &bytes);
  if (!image || bytes > image->size || image->entry >= image->data ||
      image->data & (PGSIZE - 1) || image->size >= TRAPFRAME -
      (LAB3_GUARD_PAGES + USERSTACK + 1UL) * PGSIZE)
    return -1;
  pagetable_t next = load_image(p, image, bytes, &heap);
  if (!next)
    return -1;

  /* 从这里开始提交新映像，设置 sz/heap_start、清空旧寄存器并安装 ELF 入口与新栈顶。
   * 用户返回前 usertrapret 会重填内核页表/栈/陷入入口；旧页表已处于非活动状态，可在提交后回收。 */
  pagetable_t old = p->pagetable;
  uint64 oldsize = p->sz;
  p->pagetable = next;
  p->sz = p->heap_start = heap;
  for (uint64 i = 0; i < sizeof(*p->trapframe); i++)
    ((char *)p->trapframe)[i] = 0;
  p->trapframe->epc = image->entry;
  p->trapframe->sp = heap;
  free_user_pages(old, oldsize);
  return 0;
}

/* 调整进程堆的字节边界：正数即时分配，负数回收完整多余页，零返回当前边界；成功返回旧边界。
 * 申请失败保持 sz 原值；负数先转 long 再取反，避免最小 int 取绝对值溢出，收缩以 heap_start 为下界。 */
uint64
proc_sbrk(int n)
{
  struct proc *p = current;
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
            current->pid);
    dump_pagetable(current->pagetable);
  }
  if (enabled)
    intr_on();
  else
    intr_off();
}

/* 创建并装入第一个用户程序 sh，完整装配后先 dump，再设为 RUNNABLE 交给调度器。
 * 这里的 initproc 就是 sh，作为后续孤儿进程的收养者；首份 dump 出现在用户指令执行之前。 */
void
procinit(void)
{
  struct proc *init = allocproc();
  if (init == 0 || proc_exec(init, "sh") < 0) {
    kprintf("lab2: shell init failed\n");
    for (;;)
      ;
  }
  initproc = init;
  dump_pagetable(init->pagetable);
  init->state = RUNNABLE;
}

/* 取得调度器设置的当前进程指针，供系统调用和用户陷入使用；启动/纯调度上下文可能没有 current。 */
struct proc *
myproc(void)
{
  return current;
}

/* 扫描可运行进程，设置 current 和 RUNNING 后用 swtch 从调度器栈切入进程内核栈。
 * 进程 yield/sleep/exit 时切回这里，清除 current 再继续扫描；无任务时 wfi 等待中断事件。 */
void
scheduler(void)
{
  for (;;) {
    intr_on();
    for (int i = 0; i < NPROC; i++) {
      struct proc *p = &procs[i];
      intr_off();
      /* 检查状态到切换之间关闭本核中断，保证设备唤醒与调度状态交接不被交错破坏。
       * swtch 返回说明该进程已经主动交还执行权；它在交还前已设置对应的 RUNNABLE/SLEEPING/ZOMBIE 状态。 */
      if (p->state == RUNNABLE) {
        current = p;
        p->state = RUNNING;
        swtch(&scheduler_context, &p->context);
        current = 0;
      }
      intr_on();
    }
    asm volatile("wfi");
  }
}

/* 让出当前 CPU：先把自己放回 RUNNABLE，再保存内核现场并恢复调度器现场。
 * 下一次被选中时，从本次 swtch 返回后继续执行，用户寄存器仍保存在各自 trapframe 中。 */
void
proc_yield(void)
{
  struct proc *p = current;
  intr_off();
  p->state = RUNNABLE;
  swtch(&p->context, &scheduler_context);
}

/* 调用方在关闭中断且已确认条件未满足时登记 chan，再设为 SLEEPING 并切回调度器。
 * chan 只是等待条件标识；被唤醒重新运行后清掉它，调用方还需循环复查实际条件。 */
void
proc_sleep(void *chan)
{
  struct proc *p = current;
  p->chan = chan;
  p->state = SLEEPING;
  swtch(&p->context, &scheduler_context);
  p->chan = 0;
}

/* 把同一 chan 上的睡眠进程改为 RUNNABLE，只登记可运行状态，不在中断里直接执行该进程。
 * 当前调用来自 UART 或已有中断保护的退出路径，配合 sleep 的原子登记避免丢失唤醒。 */
void
proc_wakeup(void *chan)
{
  for (int i = 0; i < NPROC; i++) {
    struct proc *p = &procs[i];
    if (p->state == SLEEPING && p->chan == chan)
      p->state = RUNNABLE;
  }
}

/* 建立子进程的独立页和上下文，继承父地址边界并逐页深拷贝；失败清理子资源，父进程保持原样。
 * 父返回子 PID，子返回 0，区别来自子 trapframe.a0；子进入 U 态前会重填自己的内核返回环境。 */
int
proc_fork(void)
{
  struct proc *parent = current;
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
  child->parent = parent;
  child->state = RUNNABLE;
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
  struct proc *parent = current;

  for (;;) {
    int found = 0;
    intr_off();
    for (int i = 0; i < NPROC; i++) {
      struct proc *child = &procs[i];
      if (child->parent != parent)
        continue;
      found = 1;
      if (child->state == ZOMBIE) {
        int pid = child->pid;
        if (status)
          *status = child->xstatus;

        /* 已认领的僵尸进程不会再次运行，可以先开放中断再做大范围页回收，保持 UART/时钟响应。
         * 释放完资源后才返回 PID，此时进程槽已经恢复 UNUSED，父进程也只回收该子进程一次。 */
        intr_on();
        freeproc(child);
        return pid;
      }
    }
    if (!found) {
      intr_on();
      return -1;
    }
    /* 仍有子进程但尚未退出，父进程以自身指针作为等待通道，关闭中断完成“检查→登记睡眠”。
     * 子退出会在相同通道 wakeup；恢复后重新扫描，避免把一次唤醒误当成已有可回收子进程。 */
    proc_sleep(parent);
    intr_on();
  }
}

/* 记录退出状态并变为 ZOMBIE，唤醒父进程等待回收，再永久切离当前执行流。
 * 先把自己的子进程转交 initproc，已退出的孤儿也通知收养者；当前栈由父进程回收，退出时不自释放。 */
void
proc_exit(int status)
{
  struct proc *p = current;
  intr_off();
  for (int i = 0; i < NPROC; i++) {
    if (procs[i].parent == p) {
      procs[i].parent = initproc;
      if (procs[i].state == ZOMBIE)
        proc_wakeup(initproc);
    }
  }
  /* 先发布退出状态与 ZOMBIE，再唤醒父进程，使父亲恢复后能观察到完整的退出结果。
   * 切回调度器后本进程不再设为 RUNNABLE，尾部循环仅防止违反状态机的意外返回。 */
  p->xstatus = status;
  p->state = ZOMBIE;
  if (p->parent)
    proc_wakeup(p->parent);
  swtch(&p->context, &scheduler_context);
  for (;;)
    ;
}
