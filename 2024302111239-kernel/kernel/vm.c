/* 【Lab3·MMU / Sv39 页表】用户程序发出虚拟地址，
 * 硬件 MMU 才负责查 TLB、必要时逐级查页表并得到物理地址。
 * 本文件不模拟 MMU，而是由内核创建页表、填写 PTE 权限并提供 copyin/copyout，供硬件地址翻译使用。 */
/* 【Lab3·地址映射】真正翻译每次访存的是硬件 MMU；这里的 C 代码负责建立并修改 MMU 读取的 Sv39 页表。
 * 【映射与物理页的关系】建立 PTE 要分配中间页表，但实际映射到的物理数据页可能由别的函数持有，清理时要区分。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "vmcore.h"
#include "defs.h"
#include "proc.h"

/* 课程断电驱动使用 SiFive 测试设备的固定 MMIO 页。 */
#define TEST_DEVICE_PA 0x100000UL

/* 有效 PTE 的 R/W/X 全为 0 表示下一级表，带访问位的是叶项；每表 512 项，每项覆盖范围随层级变化。
 * PTE_NEW 借用非叶项的 RSW 位 9 标记本次新表；叶项的同一位是多路 COW 共享标记，二者按层级区分。 */
#define PTE_NEW (1UL << 9)
#define LEAF_BITS (PTE_R | PTE_W | PTE_X)
#define PT_ENTRIES (PXMASK + 1)
#define MAXPA (1UL << 56)
static pagetable_t kernel_pagetable;

/* 按 VPN[2]、VPN[1] 找到 L0 表，返回目标 PTE 的地址，供调用方读取或修改该项。
 * allocate 决定是否新建缺失中间表；最多新建两级，links/pages 只记录本次路径，失败就反向清理。 */
/* 【Lab3·walk / 三级页表】映射虚拟地址前，
 * 需要找到它对应的叶子页表项 PTE；根页表不能直接定位所有地址。
 * 依据 VA 的三级索引逐层查找，允许创建时才分配缺失的中间页表，最终返回叶子 PTE 的地址。 */
static pte_t *
walk(pagetable_t table, uint64 va, int allocate)
{
  pte_t *links[2];
  pagetable_t pages[2];
  int used = 0;

  if (va >= MAXVA)
    return 0;
  /* Sv39 的地址索引各占 9 位，PX(level,va) 选择本级表项；PTE2PA 解码下一级表的物理页地址。
   * 中间级遇到叶项会拒绝继续，防止把实际数据页当成另一张页表解引用。 */
  for (int level = 2; level > 0; level--) {
    pte_t *pte = &table[PX(level, va)];
    if (*pte & PTE_V) {
      if (*pte & LEAF_BITS)
        goto fail;
      table = (pagetable_t)PTE2PA(*pte);
    } else {
      if (!allocate)
        goto fail;
      pagetable_t next = (pagetable_t)kalloc();
      if (next == 0)
        goto fail;
      /* 先记下父链接与新页，再把它发布为 V|PTE_NEW 的中间项；用户数据页的 R/W/X/U 由叶项设置。
       * 这些临时记录使后续分配失败时能只撤销本次资源，已有表仍由原地址空间拥有。 */
      links[used] = pte;
      pages[used++] = next;
      *pte = PA2PTE(next) | PTE_V | PTE_NEW;
      table = next;
    }
  }
  return &table[PX(0, va)];
/* 当前路径走到一半失败时，按后建先拆的顺序清除父链接、刷新 TLB、归还中间页。
 * 先撤销可达关系再释放，避免后续遍历追进已经重新分配的物理页。 */
fail:
  while (used) {
    used--;
    *links[used] = 0;
    sfence_vma();
    kfree(pages[used]);
  }
  return 0;
}

/* 只查已有映射的 L0 PTE，查询不会申请新页；返回 0 表示地址越界或中间路径缺失/不适用。 */
pte_t *
vmwalk(pagetable_t table, uint64 va)
{
  return walk(table, va, 0);
}

/* 收尾一次映射事务：成功时清掉 PTE_NEW；失败时清除本次叶项并释放本次标记的中间表。
 * base 是当前表覆盖范围起点，start/end 是本次区间，逐级裁剪交集，保护区间外和原先已有的空表。 */
static void
mapfinish(pagetable_t table, int level, uint64 base,
          uint64 start, uint64 end, int rollback)
{
  /* span 表示本级单个 PTE 覆盖多少虚拟地址，L2/L1/L0 分别为 1 GB、2 MB、4 KB。
   * 先取请求区间与当前表范围的交集，再计算首末下标，避免整表处理影响旧映射。 */
  uint64 span = 1UL << PXSHIFT(level);
  uint64 lo = start > base ? start : base;
  uint64 hi = end < base + PT_ENTRIES * span ? end : base + PT_ENTRIES * span;

  if (lo >= hi)
    return;
  for (uint64 i = (lo - base) / span; i <= (hi - 1 - base) / span; i++) {
    pte_t *pte = &table[i];
    if (!(*pte & PTE_V))
      continue;
    if (level && !(*pte & LEAF_BITS)) {
      pagetable_t child = (pagetable_t)PTE2PA(*pte);
      /* 先处理子表中的叶项，再检查父项是否带本次新建标记；失败只释放带标记的表。
       * 已有父表可包含旧映射，故即使本次失败也保留它；成功只清软件标记，映射继续有效。 */
      mapfinish(child, level - 1, base + i * span, start, end, rollback);
      if (*pte & PTE_NEW) {
        if (rollback) {
          *pte = 0;
          sfence_vma();
          kfree(child);
        } else {
          *pte &= ~PTE_NEW;
        }
      }
    } else if (rollback) {
      *pte = 0;
    }
  }
}

/* 建立整个 VA 区间到连续 PA 区间的映射，成功 0、失败 -1，重复映射会保留旧项并报错。
 * 事务只拥有自己申请的中间表；传入物理页的所有权仍在调用方，失败时由调用方归还叶页。 */
/* 【Lab3·vmmap / 建立映射】分配了物理页以后，用户或内核还必须知道哪个虚拟地址能够访问它。
 * 先验证对齐、权限和旧映射，再调用 walk 定位 PTE，
 * 逐页写入物理页号与权限；失败则撤销本轮修改。 */
int
vmmap(pagetable_t table, uint64 va, uint64 pa, uint64 size, int flags)
{
  uint64 done;
  int allowed = LEAF_BITS | PTE_U | PTE_A | PTE_D | PTE_COW | PTE_RSW1;

  /* VA、PA、size 都须页对齐，范围检查用减法避免加法溢出；W 必须伴随 R，叶项至少能读或执行。
   * 只接受规定的权限/状态位，V 由映射函数统一设置，避免调用方传入不合法 PTE 编码。 */
  if ((va | pa | size) & (PGSIZE - 1))
    return -1;
  if (!size || va >= MAXVA || size > MAXVA - va ||
      pa >= MAXPA || size > MAXPA - pa ||
      (flags & ~allowed) || !(flags & (PTE_R | PTE_X)) ||
      ((flags & PTE_W) && !(flags & PTE_R)) ||
      ((flags & PTE_W) && (flags & PTE_COW)))
    return -1;

  /* 先预查整个目标区间的已有有效叶项，发现冲突在写入前返回，以保持旧映射完整。
   * 真正建立映射时才按需申请中间表，页号由 PA2PTE 编码，权限附在叶项低位。 */
  for (uint64 offset = 0; offset < size; offset += PGSIZE) {
    pte_t *pte = walk(table, va + offset, 0);
    if (pte && (*pte & PTE_V))
      return -1;
  }
  for (done = 0; done < size; done += PGSIZE) {
    pte_t *pte = walk(table, va + done, 1);
    if (pte == 0)
      break;
    *pte = PA2PTE(pa + done) | flags | PTE_V;
  }
  /* done 记录实际成功映射的字节数：若未完成，收尾只撤销此前已完成部分，当前失败路径已由 walk 清理。
   * 无论提交还是回滚都刷新本 hart 的 TLB，使后续访问按最终页表而非陈旧缓存执行。 */
  mapfinish(table, 2, 0, va, va + done, done != size);
  sfence_vma();
  return done == size ? 0 : -1;
}

/* 翻译一个用户地址并核对 V/U 及本次读或写许可，失败返回 0，成功返回物理页基址加页内偏移。
 * 高地址 trapframe/跳板虽有效但 U=0，因此系统调用不能借此接口访问它们；内核 RAM 恒等映射使返回 PA 可用。 */
uint64
vmaddr(pagetable_t table, uint64 va, int write)
{
  pte_t *pte = walk(table, va, 0);
  if (pte == 0 || !(*pte & PTE_V) || !(*pte & PTE_U) ||
      !(*pte & (write ? PTE_W : PTE_R)))
    return 0;
  return PTE2PA(*pte) + (va & (PGSIZE - 1));
}

/* 在显式解除映射后递归回收空中间表，返回当前表是否已空；这里始终不释放叶子数据页。
 * 先拆掉指向空子表的 PTE 并刷新，再归还子表物理页；当前根表的释放留给 vmfree。 */
static int
prune(pagetable_t table, int level)
{
  int empty = 1;
  for (int i = 0; i < PT_ENTRIES; i++) {
    pte_t *pte = &table[i];
    if (!(*pte & PTE_V))
      continue;
    if (level && !(*pte & LEAF_BITS)) {
      pagetable_t child = (pagetable_t)PTE2PA(*pte);
      if (prune(child, level - 1)) {
        *pte = 0;
        sfence_vma();
        kfree(child);
        continue;
      }
    }
    empty = 0;
  }
  return empty;
}

/* 移除指定页区间，release 决定是否同时归还叶子物理页；缺失页直接跳过，适配 guard 空洞。
 * 顺序为清 PTE→刷 TLB→可选 kfree，防止旧映射仍能访问已转交其他所有者的页。 */
void
vmunmap(pagetable_t table, uint64 va, uint64 size, int release)
{
  if (!size || (va | size) & (PGSIZE - 1) ||
      va >= MAXVA || size > MAXVA - va)
    return;
  for (uint64 offset = 0; offset < size; offset += PGSIZE) {
    pte_t *pte = walk(table, va + offset, 0);
    if (pte && (*pte & PTE_V) && (*pte & LEAF_BITS)) {
      uint64 pa = PTE2PA(*pte);
      *pte = 0;
      sfence_vma();
      if (release)
        kfree((void *)pa);
    }
  }
  /* 所有叶项处理结束后统一清理空的中间表，避免只释放用户数据却遗留页表页。
   * 这是主动解映射的清理阶段，与 vmmap 失败时只回收本次新表的规则不同。 */
  prune(table, 2);
}

/* 递归释放页表结构本身，遇到叶项只略过，不接管它背后的数据页。
 * 进程销毁需先解除并释放低地址用户页，再调用本函数；trapframe 独立释放，公共跳板继续保留。 */
static void
freewalk(pagetable_t table)
{
  for (int i = 0; i < PT_ENTRIES; i++) {
    pte_t entry = table[i];
    if ((entry & PTE_V) && !(entry & LEAF_BITS))
      freewalk((pagetable_t)PTE2PA(entry));
  }
  kfree(table);
}

/* 接受空指针或根页表，统一销毁页表结构；调用方须提前处理自己拥有的叶子页，避免内存泄漏。 */
void
vmfree(pagetable_t table)
{
  if (table)
    freewalk(table);
}

/* 把用户范围从 start 扩展到 end，按页即时申请清零页，作为 EAGER sbrk 的实际分配操作。
 * start 向上取整，因此已存在的末尾半页继续保留；成功 0，失败撤销本次全部新增映射并返回 -1。 */
int
vmalloc(pagetable_t table, uint64 start, uint64 end, int flags)
{
  uint64 va;
  if (start > end || end > TRAPFRAME)
    return -1;
  start = PGROUNDUP(start);
  for (va = start; va < end; va += PGSIZE) {
    void *page = kalloc();
    if (page == 0)
      break;
    if (vmmap(table, va, (uint64)page, PGSIZE, flags) < 0) {
      kfree(page);
      break;
    }
  }
  /* 逐页分配在任意位置失败，都解除 [start,va) 的本次有效页，并由 vmunmap 清理空中间表。
   * 失败页若已取得但尚未映射，前面的分支已单独 kfree，确保每份资源只归还一次。 */
  if (va < end) {
    vmunmap(table, start, va - start, 1);
    return -1;
  }
  return 0;
}

/* 为 fork 建立只读共享映射：可写页变为 COW，只读代码页保持只读，保护页单独分配。
 * 子表全部建立后才修改父表；中途失败先回滚子映射及引用，父表保持原样。 */
/* 【Lab5·vmclone / COW fork】旧 fork 给子进程复制整份用户内存，
 * Shell 随后 exec 时很多复制立即白费。
 * 这里给子进程建立独立页表，却映射父进程原有物理页并增加引用计数；原可写页在父子 PTE 中改成只读 COW。
 * 最后刷新 TLB 使写保护生效；只读页无需伪装成 COW，失败时应恢复已有映射与引用。 */
int
vmclone(pagetable_t dst, pagetable_t src, uint64 size)
{
  if (size > MAXVA)
    return -1;
  for (uint64 va = 0; va < size; va += PGSIZE) {
    pte_t *pte = walk(src, va, 0);
    if (pte == 0 || !(*pte & PTE_V))
      continue;
    if (!(*pte & LEAF_BITS))
      goto fail;
    /* 栈保护页没有用户权限，子进程单独分配零页并保持同样的无用户权限。 */
    if (!(*pte & PTE_U)) {
      void *guard = kalloc();
      if (!guard)
        goto fail;
      int flags = PTE_FLAGS(*pte) & ~(PTE_V | PTE_A | PTE_D);
      if (vmmap(dst, va, (uint64)guard, PGSIZE, flags) < 0) {
        kfree(guard);
        goto fail;
      }
      continue;
    }
    uint64 pa = PTE2PA(*pte);
    int flags = PTE_FLAGS(*pte) & ~(PTE_V | PTE_A | PTE_D);
    /* 原本可写的页面清 W、置 COW；已只读的代码页没有 COW 标记，非法写入仍会被拒绝。
     * 学号方案 0 在新增第三份引用前设置 RSW1；它位于叶项，和中间项的 PTE_NEW 不混用。 */
    if (flags & PTE_W)
      flags = (flags & ~PTE_W) | PTE_COW;
#if LAB5_REFCNT_SCHEME == 0
    if (kref_get(pa) >= 2)
      flags |= PTE_RSW1;
#endif
    if (vmmap(dst, va, pa, PGSIZE, flags) < 0)
      goto fail;
    kref_inc(pa);
  }

  /* 子进程仍处于 USED，成功前无法被调度；此时逐页同步父表写保护，随后刷新父进程的旧 TLB。
   * 本轮单 hart 中内核态时钟中断不调度，因此父表在提交前不会被用户代码写入。 */
  for (uint64 va = 0; va < size; va += PGSIZE) {
    pte_t *parent = walk(src, va, 0);
    if (parent == 0 || !(*parent & PTE_V))
      continue;
    pte_t *child = walk(dst, va, 0);
    if (child == 0 || !(*child & PTE_V))
      panic("cow clone: missing child mapping");
    if (*child & PTE_COW)
      *parent = (*parent & ~PTE_W) | PTE_COW;
    if (*child & PTE_RSW1)
      *parent |= PTE_RSW1;
  }
  sfence_vma();
  return 0;
fail:
  vmunmap(dst, 0, PGROUNDUP(size), 1);
  return -1;
}

/* 记录一次真实复制，供 pmc(0) 与本进程预算使用；只有目标表属于当前进程时才增加其预算。
 * 等于预算的那一次打印告警，之后继续复制；内核自测的临时页表不归属任何进程。 */
static void
record_cow_copy(pagetable_t table)
{
  kcow_record_copy();
  struct proc *p = myproc();
  if (p == 0 || p->pagetable != table)
    return;
  acquire(&p->lock);
  uint64 copies = ++p->cow_copies;
  int pid = p->pid;
  release(&p->lock);
  if (copies == LAB5_COW_BUDGET)
    kprintf("[cow] pid=%d reached budget=%d, continue copying\n",
            pid, LAB5_COW_BUDGET);
}

/* 将一个合法 COW 叶项变为可写：只有一份引用时原地恢复，多份引用时复制完整物理页。
 * 新映射先发布并刷新 TLB，再递减旧页引用；只有实际分配并复制才计入 pmc 和进程预算。 */
/* 【Lab5·cow_alloc / 写时复制】用户写共享页时，
 * MMU 发现 W=0 触发写缺页；内核必须先判断它是否真是 COW。
 * 如果 refcnt=1，只恢复当前 PTE 的写权限；若仍被多人引用，就分配新页复制数据，再把当前 PTE 指向新页。
 * 更新写权限与 COW 标志并刷新 TLB，返回后重新执行刚才失败的写指令。 */
int
cow_alloc(pagetable_t table, uint64 va)
{
  if (table == 0 || va >= MAXVA)
    return -1;
  pte_t *pte = walk(table, PGROUNDDOWN(va), 0);
  if (pte == 0 || !(*pte & PTE_V) || !(*pte & PTE_U) || !(*pte & PTE_R))
    return -1;
  if (*pte & PTE_W)
    return 0;
  if (!(*pte & PTE_COW))
    return -1;
// 【Lab5·refcnt 决定是否复制】因为物理页可能被父子共享，引用数为 1 时只恢复写权限；大于 1 才分配新页，避免覆盖别人数据。
  uint64 oldpa = PTE2PA(*pte), refs = kref_get(oldpa);
  if (refs == 0)
    panic("cow: unowned page");
  if (refs == 1) {
    *pte = (*pte & ~(PTE_COW | PTE_RSW1)) | PTE_W;
    sfence_vma();
    return 0;
  }
  /* 分配失败时旧 PTE 和旧引用均未改变；成功后复制内容，再把目标进程改指向独占新页。 */
  uchar *page = kalloc();
  if (!page)
    return -1;
  for (uint64 i = 0; i < PGSIZE; i++)
    page[i] = ((const uchar *)oldpa)[i];
  uint64 flags = PTE_FLAGS(*pte) & ~(PTE_COW | PTE_RSW1);
  *pte = PA2PTE((uint64)page) | flags | PTE_W;
  sfence_vma();
  kfree((void *)oldpa);
  record_cow_copy(table);
  return 0;
}

/* 预先检查整个用户缓冲的地址范围与逐页权限，成功 0、失败 -1；用 MAXVA-va 判断尾部溢出。
 * 第一遍只检查权限，第二遍才分离写入所需的 COW 页，避免后页非法时先修改前页映射。 */
/* 【Lab3/5·vmcheck / 用户指针检查】用户传给系统调用的指针可能越界、
 * 不可访问，内核不能直接相信它。
 * 先检查长度是否越界，再逐页核对用户权限；写入 COW 页时先处理复制，确认安全后才允许数据搬运。 */
int
vmcheck(pagetable_t table, uint64 va, uint64 count, int write)
{
  if (va >= MAXVA || count > MAXVA - va)
    return -1;
  uint64 start = va, total = count;
  while (count) {
    uint64 n = PGSIZE - (va & (PGSIZE - 1));
    pte_t *pte = walk(table, va, 0);
    if (pte == 0 || !(*pte & PTE_V) || !(*pte & PTE_U) ||
        !(*pte & PTE_R) || (write && !(*pte & (PTE_W | PTE_COW))))
      return -1;
    if (n > count)
      n = count;
    va += n;
    count -= n;
  }
  /* 通过完整范围检查后，逐页恢复或复制 COW 映射；零长度请求不会触碰任何页。 */
  while (write && total) {
    uint64 n = PGSIZE - (start & (PGSIZE - 1));
    if (cow_alloc(table, start) < 0)
      return -1;
    if (n > total)
      n = total;
    start += n;
    total -= n;
  }
  return 0;
}

/* 受控搬运的共享实现：out=1 为内核→用户，否则为用户→内核；先检查全范围，再逐页执行复制。
 * 每块最多复制当前页剩余字节，不能假定相邻虚拟页在物理内存也相邻；只有翻译后的 PA 被解引用。 */
static int
copyuser(pagetable_t table, void *kernel, uint64 user, uint64 count, int out)
{
  uchar *buffer = kernel;
  if (vmcheck(table, user, count, out) < 0)
    return -1;
  while (count) {
    uint64 n = PGSIZE - (user & (PGSIZE - 1));
    uchar *page = (uchar *)vmaddr(table, user, out);
    if (n > count)
      n = count;
    /* 预检查已完成 COW 分离，这里重新翻译本页，再按方向搬运并推进双方位置。 */
    for (uint64 i = 0; i < n; i++) {
      if (out)
        page[i] = buffer[i];
      else
        buffer[i] = page[i];
    }
    buffer += n;
    user += n;
    count -= n;
  }
  return 0;
}

/* 把 src 用户虚拟地址处的 count 字节读入内核 dst；U/R 任一不足、缺页或越界均返回 -1。 */
/* 【Lab3·copyin】内核读取用户参数时，用户虚拟地址不能直接当成内核内存指针。
 * 先检查用户页表权限并按页换算地址，再将用户数据安全复制到内核。 */
int
copyin(pagetable_t table, void *dst, uint64 src, uint64 count)
{
  return copyuser(table, dst, src, count, 0);
}

/* 把内核 src 写入用户 dst；预检查允许原本可写的 COW 页并先分离，真正只读页仍拒绝。 */
/* 【Lab3/5·copyout】内核需要把读取结果写回用户缓冲区。
 * 先检查用户页表及写权限，必要时处理 COW，再逐页把内核数据复制到用户空间。 */
int
copyout(pagetable_t table, uint64 dst, const void *src, uint64 count)
{
  return copyuser(table, (void *)src, dst, count, 1);
}

/* 从用户地址读取零结尾字符串，max 限制包括终止符在内的可读长度；缺页、越界或未遇零返回 -1。
 * 逐页翻译，再在本页内找终止符，因此字符串跨页时也核对下一页权限，找到零立即成功结束。 */
int
copyinstr(pagetable_t table, char *dst, uint64 src, uint64 max)
{
  if (src >= MAXVA || max > MAXVA - src)
    return -1;
  while (max) {
    uint64 pa = vmaddr(table, src, 0);
    uint64 n = PGSIZE - (src & (PGSIZE - 1));
    if (!pa)
      return -1;
    if (n > max)
      n = max;
    for (uint64 i = 0; i < n; i++) {
      *dst = ((const char *)pa)[i];
      if (*dst++ == 0)
        return 0;
    }
    src += n;
    max -= n;
  }
  return -1;
}

/* 按 PTE 下标递增递归遍历有效项，非叶项打印层级与下一级 PA，叶项打印最终页 PA。
 * 权限串固定 R/W/X/U 顺序，A/D 直接读取真实 PTE；无效 guard 项自然不会出现在输出中。 */
static void
dumpwalk(pagetable_t table, int level, uint64 base)
{
  for (int i = 0; i < PT_ENTRIES; i++) {
    pte_t pte = table[i];
    if (!(pte & PTE_V))
      continue;
    uint64 va = base + ((uint64)i << PXSHIFT(level));
    char perm[5] = { pte & PTE_R ? 'r' : '-', pte & PTE_W ? 'w' : '-',
                     pte & PTE_X ? 'x' : '-', pte & PTE_U ? 'u' : '-', 0 };
    if (pte & LEAF_BITS) {
      kprintf("LEAF va=0x%lx pa=0x%lx perm=%s ad=%c%c\n", va, PTE2PA(pte),
              perm, pte & PTE_A ? 'a' : '-', pte & PTE_D ? 'd' : '-');
    } else {
      kprintf("L%d va=0x%lx pa=0x%lx perm=%s\n", level, va, PTE2PA(pte), perm);
      dumpwalk((pagetable_t)PTE2PA(pte), level - 1, va);
    }
  }
}

/* 用课程规定的 begin/end 包围一份给定页表的实际映射，既用于首进程启动，也用于现场重放。
 * 该函数遍历并打印，调用者须选择进程/启动上下文；UART 中断只登记请求，不直接执行它。 */
void
dump_pagetable(pagetable_t table)
{
  kprintf("DUMP-PAGETABLE begin\n");
  dumpwalk(table, 2, 0);
  kprintf("DUMP-PAGETABLE end\n");
}

/* 建立内核根表：把全部 RAM 恒等映射，再映射 UART、PLIC 与双方共用的高地址跳板。
 * 只读链接脚本未给 etext，RAM 按本阶段约束使用 RWX；时钟用 CSR，无需 CLINT MMIO 映射。 */
/* 【Lab3·vmkernel / 内核页表】启用 Sv39 后，
 * 内核仍需要访问自身代码、物理内存和 UART 等设备。
 * 将 RAM 与外设地址映射进同一内核页表，再映射 trampoline，最后交给 satp 启用。 */
pagetable_t
vmkernel(void)
{
  extern char trampoline[], trampoline_end[];
  uint64 tramp_pa = (uint64)trampoline;
  pagetable_t table;

  /* 跳板必须起于页边界且长度最多一页，才能让切换 satp 前后的取指都落在同址映射内。
   * 映射全部成功后才发布 kernel_pagetable；失败仅销毁新表，固定 RAM/设备页本身不属于这些表。 */
  if ((tramp_pa & (PGSIZE - 1)) || (uint64)trampoline_end <= tramp_pa ||
      (uint64)trampoline_end - tramp_pa > PGSIZE)
    return 0;
  table = kalloc();
  if (table == 0)
    return 0;
  if (vmmap(table, KERNBASE, KERNBASE, PHYSTOP - KERNBASE,
            PTE_R | PTE_W | PTE_X) < 0 ||
      vmmap(table, UART0, UART0, PGSIZE, PTE_R | PTE_W) < 0 ||
      vmmap(table, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W) < 0 ||
      vmmap(table, TEST_DEVICE_PA, TEST_DEVICE_PA, PGSIZE, PTE_R | PTE_W) < 0 ||
      vmmap(table, PLIC, PLIC, 0x400000, PTE_R | PTE_W) < 0 ||
      vmmap(table, TRAMPOLINE, tramp_pa, PGSIZE, PTE_R | PTE_X) < 0) {
    vmfree(table);
    return 0;
  }
  kernel_pagetable = table;
  return table;
}

/* 创建用户根表并安装顶部两页：trampoline RX、trapframe RW，两者 U 位均为 0，只准 S 态使用。
 * 跳板物理页全进程共享，trapframe 物理页由各进程独占；代码、数据、guard 和栈稍后由 proc.c 装配。 */
/* 【Lab3·vmuser / 用户页表】不同进程必须拥有彼此隔离的虚拟地址空间，不能共用一份用户页表。
 * 先分配新的根页表，再放入共享跳板和当前进程独有的 Trapframe；
 * 程序段与用户栈由 exec 继续映射。 */
pagetable_t
vmuser(uint64 trapframe)
{
  extern char trampoline[];
  pagetable_t table = kalloc();
  if (table == 0)
    return 0;
  if (vmmap(table, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X) < 0 ||
      vmmap(table, TRAPFRAME, trapframe, PGSIZE, PTE_R | PTE_W) < 0) {
    vmfree(table);
    return 0;
  }
  return table;
}

/* 把根页表 PA 转为 PPN 并组合 Sv39 MODE 位，只生成寄存器数值；调用方负责写 satp 和刷新 TLB。 */
uint64
vmsatp(pagetable_t table)
{
  return MAKE_SATP(table);
}

/* 返回已经完整构建并发布的内核根表，用于用户 trapframe 中记录陷入时应切回的内核地址空间。 */
pagetable_t
vmkernel_table(void)
{
  return kernel_pagetable;
}
