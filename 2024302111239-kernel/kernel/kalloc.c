/* 物理页分配器：用位图记录每个 4 KB 页是否空闲，按学号指定顺序分配，并保留末尾配额。
 * 仅启动/进程上下文取还页，中断处理不分配；屏蔽中断只保护位图和计数，页内容填充放在其外。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"

/* 每个 uint64 管理 64 页，位为 1 表示空闲；RAM_PAGES 由实际 RAM 区间与页大小计算。
 * FREE_POISON 是释放后填充的诊断字节，便于观察悬挂指针；重新分配仍清零，隔离前一个使用者的数据。 */
#define RAM_PAGES ((PHYSTOP - KERNBASE) / PGSIZE)
#define WORD_BITS 64
#define FREE_POISON 0xa5
static uint64 available[(RAM_PAGES + WORD_BITS - 1) / WORD_BITS];
/* first_page 是首个可分配物理页，page_count 是扣除末尾配额后的总页数，free_count 是当前空闲数。
 * hint 记录最低候选位图字，释放低地址页时回退，使升序策略始终能重新找到最低空闲页。 */
static uint64 first_page, page_count, free_count, hint;

/* 非法释放表示内核所有权或地址不变量已经破坏，因此打印诊断并停驻，阻止继续损坏分配器。
 * 普通资源耗尽通过 kalloc 返回 0 处理，与这里的非法页、重复释放分属不同错误。 */
static void
invalid_free(void)
{
  kprintf("lab3: invalid physical page release\n");
  for (;;)
    asm volatile("wfi");
}

/* 将内核末尾向上按页对齐，托管到 PHYSTOP 之前，并从末尾扣除 LAB3_MEMCAP_DELTA 页。
 * 位图位对应“相对 first_page 的页序号”；内核自身与保留尾页始终不进入可分配集合。 */
void
kinit(uint64 start)
{
  first_page = PGROUNDUP(start);
  page_count = (PHYSTOP - first_page) / PGSIZE - LAB3_MEMCAP_DELTA;
  free_count = page_count;
  hint = 0;
  for (uint64 i = 0; i < page_count; i++)
    available[i / WORD_BITS] |= 1UL << (i % WORD_BITS);
}

/* 返回当前空闲页数供压力测试和 Control+P 观测；取页减一、还页加一，是检查回滚泄漏的依据。 */
uint64
kfreecount(void)
{
  return free_count;
}

/* 返回本次启动固定的托管总页数，已扣除内核区和学号保留页；它与随分配变化的空闲数不同。 */
uint64
kpagecount(void)
{
  return page_count;
}

/* 归还一个独占物理页：先检查托管范围、页对齐与位图占用状态，再填充诊断字节并发布空闲位。
 * 调用方须先撤销仍可访问该页的映射；分配器只管理物理页状态，无法替调用方清除陈旧 PTE。 */
void
kfree(void *page)
{
  uint64 pa = (uint64)page;
  uint64 index, mask;
  int enabled = intr_get();

  /* 物理地址必须对应一个完整托管页，页号通过减去 first_page 再除以页大小得到。
   * 空闲位已为 1 表示该页此前已经归还，再次释放会把同一资源交给多个使用者，因此立即停驻。 */
  if (pa < first_page || (pa - first_page) / PGSIZE >= page_count ||
      (pa & (PGSIZE - 1)))
    invalid_free();
  index = (pa - first_page) / PGSIZE;
  mask = 1UL << (index % WORD_BITS);
  if (available[index / WORD_BITS] & mask)
    invalid_free();

  /* 先写入 poison，再设置空闲位，保证下一次分配得到的页面已经完成上一轮释放处理。
   * 单 hart 中断不取还页，故长的逐字节填充可放在位图更新的短临界区之外。 */
  for (uint64 i = 0; i < PGSIZE; i++)
    ((uchar *)page)[i] = FREE_POISON;
  /* 发布空闲位和增加计数必须作为一组更新；若归还更低地址页，就同步回退 hint。
   * 只恢复进入函数时已开启的中断，保持启动及已有临界区的调用状态。 */
  intr_off();
  available[index / WORD_BITS] |= mask;
  if (index / WORD_BITS < hint)
    hint = index / WORD_BITS;
  free_count++;
  if (enabled)
    intr_on();
}

/* 按课程参数选择页号：0 选最低空闲位，1 从最高页倒查，其余分支选当前空闲集合的中间项。
 * 由 kalloc 在 free_count>0 且中断关闭时调用；只负责选取，不改位图与计数。 */
static uint64
select_page(void)
{
/* 当前学号走升序分支：跳过整字为 0 的位图字，再找该字中最低的 1 位。
 * 完整页号等于“字下标×64+位下标”，由 kalloc 换算回物理地址。 */
#if LAB3_ALLOC_ORDER == 0
  while (available[hint] == 0)
    hint++;
  uint64 bit = 0;
  while (!(available[hint] & (1UL << bit)))
    bit++;
  return hint * WORD_BITS + bit;
#elif LAB3_ALLOC_ORDER == 1
  uint64 index = page_count;
  while (index--)
    if (available[index / WORD_BITS] & (1UL << (index % WORD_BITS)))
      return index;
  return 0;
#else
  uint64 rank = (free_count - 1) / 2;
  for (uint64 index = 0; index < page_count; index++)
    if (available[index / WORD_BITS] & (1UL << (index % WORD_BITS))) {
      if (rank-- == 0)
        return index;
    }
  return 0;
#endif
}

/* 分配一页并把所有字节清零，成功后所有权交给调用方；耗尽返回 0，由上层决定回滚或返回错误。
 * 先将位图位清零并减少计数，再恢复中断后清零页面，避免同时把同一页分给两个调用。 */
void *
kalloc(void)
{
  int enabled = intr_get();
  uint64 index;
  uchar *page;

  intr_off();
  if (free_count == 0) {
    if (enabled)
      intr_on();
    return 0;
  }
  /* 位图位从 1 改为 0 表示从空闲池取走；配额与计数都在这一统一入口生效。
   * 退出短临界区后，根据 first_page+页号×PGSIZE 得到实际页地址，再清零后交付。 */
  index = select_page();
  available[index / WORD_BITS] &= ~(1UL << (index % WORD_BITS));
  free_count--;
  if (enabled)
    intr_on();
  page = (uchar *)(first_page + index * PGSIZE);
  for (uint64 i = 0; i < PGSIZE; i++)
    page[i] = 0;
  return page;
}
