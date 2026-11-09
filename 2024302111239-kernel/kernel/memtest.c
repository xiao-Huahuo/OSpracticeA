/* Lab 3 条件编译的内核自测，只在 LAB3_SELFTEST 构建中执行，位置在启用内核页表之后、用户运行之前。
 * 通过真实取页制造 OOM，核对回滚后页表与空闲计数；held 串起测试独占页，结束时统一归还。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

/* held 使用被占用页开头的一个指针串成私有链，不另申请庞大数组；这些页仍由测试持有，尚未释放。
 * 读取 next 后才 kfree，因为释放时的 poison 会覆盖页内原来的链指针。 */
static void *held;

/* 断言失败就打印具体检查名并停驻，阻止失败用例继续输出成功结论；正式构建不包含这条自测路径。 */
static void
check(int ok, const char *name)
{
  if (!ok) {
    kprintf("MEMTEST FAIL: %s\n", name);
    for (;;)
      asm volatile("wfi");
  }
}

/* 反复调用真实 kalloc，把剩余页压到指定预算，再把取到的页接入 held。
 * 这种方式制造与真实内存耗尽相同的失败分支，保持课程只读配额参数原样。 */
static void
consume(uint64 remaining)
{
  while (kfreecount() > remaining) {
    void *page = kalloc();
    check(page != 0, "consume");
    *(void **)page = held;
    held = page;
  }
}

/* 先取出私有链的下一页，再归还当前页；每一页只释放一次，恢复空闲池供下一用例继续运行。 */
static void
restore(void)
{
  while (held) {
    void *page = held;
    held = *(void **)page;
    kfree(page);
  }
}

/* 检查分配范围、学号顺序、页对齐和整页清零，再分配到真正返回空指针。
 * 归还后计数必须恢复，并验证 poison 与重新分配清零，覆盖页面从占用到空闲再到占用的全过程。 */
static void
allocator_test(void)
{
  extern char kernel_end[];
  uint64 before = kfreecount(), last = 0, allocated = 0;
  uchar *page;
  check(kpagecount() == (PHYSTOP - PGROUNDUP((uint64)kernel_end)) / PGSIZE -
        LAB3_MEMCAP_DELTA, "physical quota");
  /* 逐页核对实际返回结果，而非只检查分配器报告的数量；所有页都暂存，确保最终确实触达配额边界。
   * 按当前学号分支验证地址顺序，逐字节检查新页零值，随后记录本页供恢复。 */
  while ((page = kalloc()) != 0) {
    check(((uint64)page & (PGSIZE - 1)) == 0, "page alignment");
    check((uint64)page >= PGROUNDUP((uint64)kernel_end) &&
          (uint64)page < PHYSTOP - LAB3_MEMCAP_DELTA * PGSIZE, "reserved bounds");
#if LAB3_ALLOC_ORDER == 0
    check(!last || (uint64)page > last, "ascending order");
#elif LAB3_ALLOC_ORDER == 1
    check(!last || (uint64)page < last, "descending order");
#endif
    for (uint64 i = 0; i < PGSIZE; i++)
      check(page[i] == 0, "zeroed page");
    last = (uint64)page;
    *(void **)page = held;
    held = page;
    allocated++;
  }
  check(allocated == before && kfreecount() == 0, "exhaustion count");
  restore();
  check(kfreecount() == before, "allocator conservation");
  /* 选一个实际字节写入旧数据，归还后观察诊断填充值，再重新分配验证清零。
   * 这是启动自测独占页面的受控观察，运行时业务代码应在释放后停止访问该页。 */
  page = kalloc();
  page[17] = 23;
  kfree(page);
  check(page[17] == 0x5a, "freed-page poison");
  page = kalloc();
  check(page[17] == 0, "reallocated page zero");
  kfree(page);
  kprintf("MEMTEST allocator PASS pages=%lu\n", allocated);
}

/* 用 0～3 页预算构造跨 1 GB 边界的映射，强制在不同中间层失败，核对根表和页计数完全恢复。
 * 再保留旧映射、制造部分成功后失败，并人工保留空中间表，区分“本次新建资源”与“原有资源”。 */
static void
mapping_test(void)
{
  pagetable_t table = kalloc();
  check(table != 0, "test root");
  for (uint64 budget = 0; budget < 4; budget++) {
    consume(budget);
    check(vmmap(table, (1UL << 30) - PGSIZE, KERNBASE, 2 * PGSIZE, PTE_R) == -1,
          "cross-L2 OOM");
    check(kfreecount() == budget, "mapping page rollback");
    for (int i = 0; i < 512; i++)
      check(table[i] == 0, "mapping root rollback");
    restore();
  }
  /* 先建立一条旧映射，再在同一低地址分支末端跨 2 MB 边界触发 OOM。
   * 这迫使事务同时处理已有表与新需求，随后检查旧 PTE 原值、重复映射拒绝以及非法权限编码。 */
  check(vmmap(table, 0, KERNBASE, PGSIZE, PTE_R) == 0, "existing mapping");
  pte_t original = *vmwalk(table, 0);
  consume(0);
  check(vmmap(table, (1UL << 21) - PGSIZE, KERNBASE, 2 * PGSIZE, PTE_R) == -1,
        "partial mapping OOM");
  check(*vmwalk(table, 0) == original && kfreecount() == 0,
        "preserve existing mapping");
  check(vmmap(table, 0, KERNBASE, PGSIZE, PTE_R) == -1, "reject remap");
  restore();
  check(vmmap(table, MAXVA, KERNBASE, PGSIZE, PTE_R) == -1, "MAXVA bound");
  check(vmmap(table, PGSIZE, KERNBASE, PGSIZE, PTE_W) == -1, "illegal W-only PTE");
  vmunmap(table, 0, PGSIZE, 0);

  /* 预先造出空 L1/L0 表，再从已有 L0 的最后一项开始映射；下一页需新表时因 OOM 失败。
   * 回滚应清掉本次叶项，同时保留原有空表及原计数，避免把“当前为空”误判为“本次创建”。 */
  pagetable_t middle = kalloc(), leaf = kalloc();
  check(middle && leaf, "preexisting empty branch");
  table[0] = PA2PTE(middle) | PTE_V;
  middle[0] = PA2PTE(leaf) | PTE_V;
  consume(0);
  check(vmmap(table, (1UL << 21) - PGSIZE, KERNBASE, 2 * PGSIZE, PTE_R) == -1,
        "empty-branch mapping OOM");
  check(table[0] == (PA2PTE(middle) | PTE_V) &&
        middle[0] == (PA2PTE(leaf) | PTE_V) && kfreecount() == 0,
        "preserve preexisting empty tables");
  check(leaf[511] == 0, "clear partial leaf in existing empty table");
  restore();
  vmfree(table);
  kprintf("MEMTEST mapping rollback PASS\n");
}

/* 构造一页 RX、一页 RW，中间留 guard 空洞；先压低页预算验证共享映射失败时父表与引用数不变。
 * 恢复后检查代码页只读共享、数据页 COW 分离及受控拷贝，继续覆盖原有跨权限和越界边界。 */
static void
copy_clone_test(void)
{
  pagetable_t src = kalloc(), dst = kalloc();
  uchar *a = kalloc(), *b = kalloc();
  check(src && dst && a && b, "copy setup");
  check(vmmap(src, 0, (uint64)a, PGSIZE, PTE_R | PTE_X | PTE_U) == 0,
        "readonly source");
  check(vmmap(src, 2 * PGSIZE, (uint64)b, PGSIZE, PTE_R | PTE_W | PTE_U) == 0,
        "writable source");
  a[0] = 19;
  b[0] = 27;
  pte_t code_before = *vmwalk(src, 0), data_before = *vmwalk(src, 2 * PGSIZE);
  consume(1);
  check(vmclone(dst, src, 3 * PGSIZE) == -1 && kfreecount() == 1,
        "clone OOM rollback");
  check(*vmwalk(src, 0) == code_before && *vmwalk(src, 2 * PGSIZE) == data_before &&
        kref_get((uint64)a) == 1 && kref_get((uint64)b) == 1,
        "clone OOM preserves source and references");
  restore();
  check(vmclone(dst, src, 3 * PGSIZE) == 0, "clone success");
  check(PTE2PA(*vmwalk(dst, 0)) == (uint64)a &&
        !(*vmwalk(dst, 0) & (PTE_W | PTE_COW)) &&
        (*vmwalk(dst, 2 * PGSIZE) & PTE_COW) &&
        (*vmwalk(src, 2 * PGSIZE) & PTE_COW) && kref_get((uint64)b) == 2,
        "clone shares readonly and protects writable pages");
  check(vmaddr(dst, PGSIZE, 0) == 0, "clone skips guard hole");
  /* 修改子空间的可写页后，父页字节仍应保持原值，以实际内容证明物理隔离。
   * 只读页允许 copyin，拒绝 copyout；接近地址上界的溢出请求也必须返回错误。 */
  char value = 44, got = 0;
  check(copyout(dst, 2 * PGSIZE, &value, 1) == 0 && b[0] == 27,
        "clone writes isolated");
  check(copyin(dst, &got, 0, 1) == 0 && got == 19, "readonly copyin");
  check(copyout(dst, 0, &value, 1) == -1, "readonly copyout rejected");
  check(copyin(src, &got, ~0UL, 2) == -1, "overflow copy rejected");
  vmunmap(src, 0, 3 * PGSIZE, 1);
  vmunmap(dst, 0, 3 * PGSIZE, 1);
  vmfree(src);
  vmfree(dst);
  kprintf("MEMTEST copy and clone PASS\n");
}

/* 两个源页跨 2 MB 边界，目标表只有足够映射首个页的页表预算。
 * 第二个页缺少页表页时，检查首个共享引用撤回、父表保持原值、目标表不残留映射。 */
static void
cow_clone_rollback_test(void)
{
  uint64 free0 = kfreecount(), shared0 = kshared_count();
  uint64 second_va = 1UL << 21;
  pagetable_t src = kalloc(), dst = kalloc();
  uchar *first = kalloc(), *second = kalloc();
  check(src && dst && first && second, "cow rollback setup");
  check(vmmap(src, 0, (uint64)first, PGSIZE, PTE_U | PTE_R | PTE_W) == 0 &&
        vmmap(src, second_va, (uint64)second, PGSIZE, PTE_U | PTE_R | PTE_W) == 0,
        "cow rollback source");
  pte_t before0 = *vmwalk(src, 0), before1 = *vmwalk(src, second_va);
  consume(2);
  check(vmclone(dst, src, second_va + PGSIZE) == -1 && kfreecount() == 2,
        "cow partial clone OOM");
  check(*vmwalk(src, 0) == before0 && *vmwalk(src, second_va) == before1 &&
        kref_get((uint64)first) == 1 && kref_get((uint64)second) == 1 &&
        vmaddr(dst, 0, 0) == 0 && kshared_count() == shared0,
        "cow partial clone rollback");
  restore();
  vmunmap(src, 0, second_va + PGSIZE, 1);
  vmfree(src);
  vmfree(dst);
  check(kfreecount() == free0, "cow rollback conservation");
  kprintf("MEMTEST COW clone rollback PASS\n");
}

/* 构造一父两子共享同一可写页，检查方案 0 的 RSW1 只作用于叶项且第三份引用确实出现。
 * 两个子表先后写入各复制一次，父表成为独占后原地恢复，最后比较页数与共享计数。 */
static void
cow_three_way_test(void)
{
  uint64 free0 = kfreecount(), shared0 = kshared_count(), copies0 = kcow_copy_count();
  pagetable_t parent = kalloc(), first = kalloc(), second = kalloc();
  uchar *page = kalloc();
  check(parent && first && second && page, "cow three-way setup");
  page[0] = 37;
  check(vmmap(parent, 0, (uint64)page, PGSIZE, PTE_U | PTE_R | PTE_W) == 0,
        "cow original page");
  check(vmclone(first, parent, PGSIZE) == 0 &&
        vmclone(second, parent, PGSIZE) == 0 && kref_get((uint64)page) == 3,
        "cow three references");
  check((*vmwalk(parent, 0) & (PTE_COW | PTE_RSW1)) == (PTE_COW | PTE_RSW1) &&
        (*vmwalk(second, 0) & (PTE_COW | PTE_RSW1)) == (PTE_COW | PTE_RSW1) &&
        kshared_count() == shared0 + 1, "cow overflow marker");
  /* 先耗尽空闲池，让真实写时复制失败；旧页表项、引用数和共享页统计都须保持不变。 */
  pte_t old_first = *vmwalk(first, 0);
  consume(0);
  check(cow_alloc(first, 0) == -1 && *vmwalk(first, 0) == old_first &&
        kref_get((uint64)page) == 3 && kshared_count() == shared0 + 1,
        "cow allocation OOM preserves sharing");
  restore();
  check(cow_alloc(first, 0) == 0 && cow_alloc(second, 0) == 0 &&
        kref_get((uint64)page) == 1 && cow_alloc(parent, 0) == 0,
        "cow split then restore");
  check(kcow_copy_count() == copies0 + 2 &&
        !(*vmwalk(parent, 0) & (PTE_COW | PTE_RSW1)) &&
        (*vmwalk(parent, 0) & PTE_W) && page[0] == 37,
        "cow exact copies and exclusive restore");
  vmunmap(parent, 0, PGSIZE, 1);
  vmunmap(first, 0, PGSIZE, 1);
  vmunmap(second, 0, PGSIZE, 1);
  vmfree(parent);
  vmfree(first);
  vmfree(second);
  check(kfreecount() == free0 && kshared_count() == shared0, "cow three-way conservation");
  kprintf("MEMTEST three-way COW PASS\n");
}

/* 把一段数据放在两页交界处，分别去掉后页的 W、U，验证失败前整段权限检查生效。
 * 前页/内核缓冲保持旧值，恢复权限后跨页复制与零结尾字符串读取才应同时成功。 */
static void
copy_boundary_test(void)
{
  pagetable_t table = kalloc();
  check(table && vmalloc(table, 0, 2 * PGSIZE, PTE_U | PTE_R | PTE_W) == 0,
        "boundary copy setup");
  pte_t *second = vmwalk(table, PGSIZE);
  *second &= ~PTE_W;
  char data[8] = "checked", buffer[8];
  check(copyout(table, PGSIZE - 4, data, sizeof(data)) == -1,
        "copyout checks final-page write permission");
  uchar *first = (uchar *)vmaddr(table, PGSIZE - 4, 0);
  for (int i = 0; i < 4; i++)
    check(first[i] == 0, "failed copyout leaves first page intact");
  *second &= ~PTE_U;
  for (int i = 0; i < sizeof(buffer); i++)
    buffer[i] = 42;
  check(copyin(table, buffer, PGSIZE - 4, sizeof(buffer)) == -1,
        "copyin checks final-page U permission");
  check(buffer[0] == 42, "failed copyin leaves destination intact");
  *second |= PTE_U | PTE_W;
  check(copyout(table, PGSIZE - 4, data, sizeof(data)) == 0 &&
        copyinstr(table, buffer, PGSIZE - 4, sizeof(buffer)) == 0,
        "cross-page copy and terminated string");
  for (int i = 0; i < sizeof(buffer); i++)
    check(buffer[i] == data[i], "cross-page data intact");
  vmunmap(table, 0, 2 * PGSIZE, 1);
  vmfree(table);
  kprintf("MEMTEST copy boundaries PASS\n");
}

/* 给临时进程保留一份可用旧空间，再只留 3 页让新映像装配中途 OOM。
 * 失败后旧根表、sz、epc 和空闲计数必须保持原值，证明 exec 在新空间完成前没有提交替换。 */
static void
exec_failure_test(void)
{
  struct proc p;
  for (uint64 i = 0; i < sizeof(p); i++)
    ((uchar *)&p)[i] = 0;
  p.trapframe = kalloc();
  check(p.trapframe != 0, "exec trapframe");
  p.pagetable = vmuser((uint64)p.trapframe);
  check(p.pagetable != 0, "exec original table");
  check(vmalloc(p.pagetable, 0, PGSIZE, PTE_R | PTE_W | PTE_U) == 0,
        "exec original data");
  p.sz = p.heap_start = PGSIZE;
  p.trapframe->epc = 123;
  pagetable_t old = p.pagetable;
  uint64 before = kfreecount();
  /* 这 3 页只够新用户表的根与高地址两级表，随后装入 hi 时会真实失败。
   * 恢复 held 后再核对总计数，最后主动销毁临时旧空间与 trapframe，避免测试本身留下资源。 */
  consume(3);
  check(proc_exec(&p, "hi", 0, 0) == -1 && kfreecount() == 3, "exec OOM rollback");
  check(p.pagetable == old && p.sz == PGSIZE && p.trapframe->epc == 123,
        "exec preserves original process");
  restore();
  check(kfreecount() == before, "exec page conservation");
  vmunmap(p.pagetable, 0, PGSIZE, 1);
  vmfree(p.pagetable);
  kfree(p.trapframe);
  kprintf("MEMTEST exec rollback PASS\n");
}

/* 依次运行各类独立用例，最外层再比较总空闲数，防止单个成功输出掩盖跨用例资源泄漏。
 * 全部检查完成才输出最终 MEMTEST PASS；正式交互构建关闭宏后跳过本轮耗尽测试。 */
void
memtest(void)
{
  uint64 before = kfreecount();
  allocator_test();
  mapping_test();
  copy_clone_test();
  cow_clone_rollback_test();
  cow_three_way_test();
  copy_boundary_test();
  exec_failure_test();
  check(kfreecount() == before, "all tests conserve physical pages");
  kprintf("MEMTEST PASS free=%lu managed=%lu\n", before, kpagecount());
}
