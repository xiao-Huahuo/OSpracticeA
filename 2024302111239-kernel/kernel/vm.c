/* Sv39 三级页表管理：将虚拟地址 VA 翻译为物理地址 PA，同时检查 PTE 页表项上的访问权限。
 * 本模块拥有中间页表；叶子映射背后的物理页由调用方拥有，映射失败时两类资源分别回滚。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "vmcore.h"
#include "defs.h"

/* 有效 PTE 的 R/W/X 全为 0 表示下一级表，带访问位的是叶项；每表 512 项，每项覆盖范围随层级变化。
 * PTE_NEW 借用硬件忽略的 RSW 位 9，只标记本次新表，提交时清掉，回滚时据此识别应释放的资源。 */
#define PTE_NEW (1UL << 9)
#define LEAF_BITS (PTE_R | PTE_W | PTE_X)
#define PT_ENTRIES (PXMASK + 1)
#define MAXPA (1UL << 56)
static pagetable_t kernel_pagetable;

/* 按 VPN[2]、VPN[1] 找到 L0 表，返回目标 PTE 的地址，供调用方读取或修改该项。
 * allocate 决定是否新建缺失中间表；最多新建两级，links/pages 只记录本次路径，失败就反向清理。 */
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
int
vmmap(pagetable_t table, uint64 va, uint64 pa, uint64 size, int flags)
{
  uint64 done;
  int allowed = LEAF_BITS | PTE_U | PTE_A | PTE_D;

  /* VA、PA、size 都须页对齐，范围检查用减法避免加法溢出；W 必须伴随 R，叶项至少能读或执行。
   * 只接受规定的权限/状态位，V 由映射函数统一设置，避免调用方传入不合法 PTE 编码。 */
  if ((va | pa | size) & (PGSIZE - 1))
    return -1;
  if (!size || va >= MAXVA || size > MAXVA - va ||
      pa >= MAXPA || size > MAXPA - pa ||
      (flags & ~allowed) || !(flags & (PTE_R | PTE_X)) ||
      ((flags & PTE_W) && !(flags & PTE_R)))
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

/* 为 fork 深拷贝 [0,size) 的有效用户页：新物理页独立，读写执行权限沿用，guard 空洞跳过。
 * 新映射清除继承来的 A/D，等硬件重新记录访问；任一步失败销毁本次目标用户区，源空间保持原样。 */
int
vmclone(pagetable_t dst, pagetable_t src, uint64 size)
{
  for (uint64 va = 0; va < size; va += PGSIZE) {
    pte_t *pte = walk(src, va, 0);
    if (pte == 0 || !(*pte & PTE_V))
      continue;
    if (!(*pte & PTE_U))
      goto fail;
    uchar *page = kalloc();
    if (page == 0)
      goto fail;
    /* 通过已验证 PTE 得到父页的物理地址，在内核恒等映射中复制整页，避免把用户 VA 直接当内核指针。
     * 映射失败时先释放尚未发布的新页，再走统一回滚；两份页表的物理页所有权始终分开。 */
    const uchar *source = (uchar *)PTE2PA(*pte);
    for (uint64 i = 0; i < PGSIZE; i++)
      page[i] = source[i];
    int flags = PTE_FLAGS(*pte) & ~(PTE_V | PTE_A | PTE_D);
    if (vmmap(dst, va, (uint64)page, PGSIZE, flags) < 0) {
      kfree(page);
      goto fail;
    }
  }
  return 0;
fail:
  vmunmap(dst, 0, PGROUNDUP(size), 1);
  return -1;
}

/* 预先检查整个用户缓冲的地址范围与逐页权限，成功 0、失败 -1；用 MAXVA-va 判断尾部溢出。
 * 每轮推进到当前页末或数据末，保证跨页后重新校验，使后页非法时可以在实际复制前拒绝整个请求。 */
int
vmcheck(pagetable_t table, uint64 va, uint64 count, int write)
{
  if (va >= MAXVA || count > MAXVA - va)
    return -1;
  while (count) {
    uint64 n = PGSIZE - (va & (PGSIZE - 1));
    if (vmaddr(table, va, write) == 0)
      return -1;
    if (n > count)
      n = count;
    va += n;
    count -= n;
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
    /* 本页物理地址已经过验证，按方向在内核缓冲与该页之间搬运；随后同时推进双方位置。
     * 整个复制中不修改页表，本轮单 hart 中断也不修改用户映射，因此预检查后的映射保持稳定。 */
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
int
copyin(pagetable_t table, void *dst, uint64 src, uint64 count)
{
  return copyuser(table, dst, src, count, 0);
}

/* 把内核 src 的 count 字节写入用户 dst；要求每页都具有 U/W，预检查失败时保持目的区原样。 */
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
