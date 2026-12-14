/* 物理页分配器：位图记录空闲页，引用计数记录每页的持有数，二者由同一把锁维护。
 * 共享页只在最后一次释放后回收；清零与毒化均在锁外完成，空闲位发布前其他调用无法取走该页。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "spinlock.h"

/* 每个 uint64 管理 64 页，位为 1 表示空闲；RAM_PAGES 由实际 RAM 区间与页大小计算。
 * FREE_POISON 是释放后填充的诊断字节，便于观察悬挂指针；重新分配仍清零，隔离前一个使用者的数据。 */
#define RAM_PAGES ((PHYSTOP - KERNBASE) / PGSIZE)
#define WORD_BITS 64
#define FREE_POISON 0x5a
/* 计数按物理地址相对 KERNBASE 的页号索引，位图仍按 first_page 起算。
 * shared 是引用数大于 1 的页数，copies 是完成的 COW 物理复制次数，均与引用数在同一锁下更新。 */
/* 【Lab3/5·物理页位图 / refcnt】内核要分配 4KB 物理页，
 * 必须知道哪几页空闲、哪几页仍被进程引用。
 * 位图记录空闲与占用，refcnt 记录每页被引用的次数，kmem.lock 保证并发修改时两个记录一致。 */
static struct {
  struct spinlock lock;
  uint64 available[(RAM_PAGES + WORD_BITS - 1) / WORD_BITS];
  uint16 refcnt[RAM_PAGES];
  uint64 free_count, hint, shared, copies;
} kmem;
static uint64 first_page, page_count;

/* 非法释放表示内核所有权或地址不变量已经破坏，因此打印诊断并停驻，阻止继续损坏分配器。
 * 普通资源耗尽通过 kalloc 返回 0 处理，与这里的非法页、重复释放分属不同错误。 */
static void
invalid_free(void)
{
  panic("kfree: invalid physical page");
}

/* 将内核末尾向上按页对齐，托管到 PHYSTOP 之前，并从末尾扣除 LAB3_MEMCAP_DELTA 页。
 * 位图位对应“相对 first_page 的页序号”；内核自身与保留尾页始终不进入可分配集合。 */
void
kinit(uint64 start)
{
  initlock(&kmem.lock, "kmem");
  first_page = PGROUNDUP(start);
  page_count = (PHYSTOP - first_page) / PGSIZE - LAB3_MEMCAP_DELTA;
  kmem.free_count = page_count;
  kmem.hint = 0;
  /* 初始页直接放入位图，引用数维持零；运行期 kfree 因此可严格拒绝未分配或重复释放的页。 */
  for (uint64 i = 0; i < page_count; i++)
    kmem.available[i / WORD_BITS] |= 1UL << (i % WORD_BITS);
}

/* 返回当前空闲页数供压力测试和 Control+P 观测；取页减一、还页加一，是检查回滚泄漏的依据。 */
uint64
kfreecount(void)
{
  acquire(&kmem.lock);
  uint64 count = kmem.free_count;
  release(&kmem.lock);
  return count;
}

/* 返回本次启动固定的托管总页数，已扣除内核区和学号保留页；它与随分配变化的空闲数不同。 */
uint64
kpagecount(void)
{
  return page_count;
}

/* 校验页属于托管范围并返回相对 first_page 的编号；引用数组下标另按 KERNBASE 计算。
 * 越界或未对齐属于内核所有权错误，禁止把这些地址放入位图。 */
static uint64
managed_index(uint64 pa)
{
  if (pa < first_page || (pa - first_page) / PGSIZE >= page_count ||
      (pa & (PGSIZE - 1)))
    invalid_free();
  return (pa - first_page) / PGSIZE;
}

/* 释放一份物理页引用：仍有持有者时只递减计数；归零后先毒化，最后才发布空闲位。
 * 归零到发布之间该页仍不在空闲池，页内容填充可安全留在锁外，减少关中断时间。 */
/* 【Lab5·kfree / 引用归零】COW 让多个页表指向同一物理页，
 * 某个进程释放映射时不能立即清掉别人正在用的数据。
 * 先检查地址再递减 refcnt；仍有人引用就只减少计数，只有最后一次引用释放才更新空闲位图。
 * 重复释放或计数下溢说明内核的引用管理出错，应立即报错而不是静默回收。 */
void
kfree(void *page)
{
  uint64 pa = (uint64)page;
  uint64 index = managed_index(pa);
  uint64 refindex = (pa - KERNBASE) / PGSIZE;
  uint64 mask = 1UL << (index % WORD_BITS);

  /* 引用数与空闲位在同一锁下核对；从 2 降至 1 时同步减少共享页计数。
   * 仍有引用时禁止写入毒化字节，否则会破坏其他进程仍在使用的页面。 */
  acquire(&kmem.lock);
  if (kmem.refcnt[refindex] == 0)
    panic("kfree: refcnt underflow");
  if (kmem.available[index / WORD_BITS] & mask)
    panic("kfree: bitmap/reference mismatch");
  if (kmem.refcnt[refindex] == 2)
    kmem.shared--;
  if (--kmem.refcnt[refindex]) {
    release(&kmem.lock);
    return;
  }
  release(&kmem.lock);

  for (uint64 i = 0; i < PGSIZE; i++)
    ((uchar *)page)[i] = FREE_POISON;
  /* 毒化完成后才重新开放分配；空闲数与最低候选位置在相同临界区内一起更新。 */
  acquire(&kmem.lock);
  kmem.available[index / WORD_BITS] |= mask;
  if (index / WORD_BITS < kmem.hint)
    kmem.hint = index / WORD_BITS;
  kmem.free_count++;
  release(&kmem.lock);
}

/* 按课程参数选择页号：0 选最低空闲位，1 从最高页倒查，其余分支选当前空闲集合的中间项。
 * 由 kalloc 在 free_count>0 且中断关闭时调用；只负责选取，不改位图与计数。 */
static uint64
select_page(void)
{
/* 当前学号走升序分支：跳过整字为 0 的位图字，再找该字中最低的 1 位。
 * 完整页号等于“字下标×64+位下标”，由 kalloc 换算回物理地址。 */
#if LAB3_ALLOC_ORDER == 0
  while (kmem.available[kmem.hint] == 0)
    kmem.hint++;
  uint64 bit = 0;
  while (!(kmem.available[kmem.hint] & (1UL << bit)))
    bit++;
  return kmem.hint * WORD_BITS + bit;
#elif LAB3_ALLOC_ORDER == 1
  uint64 index = page_count;
  while (index--)
    if (kmem.available[index / WORD_BITS] & (1UL << (index % WORD_BITS)))
      return index;
  return 0;
#else
  uint64 rank = (kmem.free_count - 1) / 2;
  for (uint64 index = 0; index < page_count; index++)
    if (kmem.available[index / WORD_BITS] & (1UL << (index % WORD_BITS))) {
      if (rank-- == 0)
        return index;
    }
  return 0;
#endif
}

/* 分配一页并清零，成功时引用数为 1；耗尽返回 0，由调用方处理回滚。
 * 位图和引用数先在锁下发布为占用状态，再于锁外清零，其他调用无法取得这一页。 */
/* 【Lab3·kalloc】创建页表或用户内存时，
 * 内核需要从受管理的 RAM 中取出一张空闲的 4KB 物理页。
 * 持 kmem.lock 查位图并占用该页、将引用数设为 1；解锁后清零内容，再把页地址交给调用者。 */
void *
kalloc(void)
{
  uint64 index;
  uchar *page;

  acquire(&kmem.lock);
  if (kmem.free_count == 0) {
    release(&kmem.lock);
    return 0;
  }
  /* 引用计数按 RAM 起点索引，空闲位按可分配区起点索引，二者通过实际物理地址关联。 */
  index = select_page();
  kmem.available[index / WORD_BITS] &= ~(1UL << (index % WORD_BITS));
  kmem.free_count--;
  page = (uchar *)(first_page + index * PGSIZE);
  kmem.refcnt[((uint64)page - KERNBASE) / PGSIZE] = 1;
  release(&kmem.lock);
  for (uint64 i = 0; i < PGSIZE; i++)
    page[i] = 0;
  return page;
}

/* 新的页表映射成功后增加一份引用；从 1 到 2 的转换使该物理页进入共享页统计。
 * 引用数组只接受已分配页，计数溢出或对空闲页增引用都表示调用者破坏所有权约定。 */
/* 【Lab5·kref_inc】fork 新建了一个指向旧物理页的子进程映射，
 * 因此该物理页多了一个使用者；这里在锁下将 refcnt 加 1，保证后续 kfree 不会过早回收。 */
void
kref_inc(uint64 pa)
{
  managed_index(pa);
  uint64 index = (pa - KERNBASE) / PGSIZE;
  acquire(&kmem.lock);
  if (kmem.refcnt[index] == 0 || kmem.refcnt[index] == (uint16)~0U)
    panic("kref: invalid increment");
  if (kmem.refcnt[index]++ == 1)
    kmem.shared++;
  release(&kmem.lock);
}

/* 在同一把锁下读取引用数和两项观测值；聚合计数随引用变化更新，避免扫描三万余页。 */
uint64
kref_get(uint64 pa)
{
  managed_index(pa);
  acquire(&kmem.lock);
  uint64 count = kmem.refcnt[(pa - KERNBASE) / PGSIZE];
  release(&kmem.lock);
  return count;
}

uint64
kshared_count(void)
{
  acquire(&kmem.lock);
  uint64 count = kmem.shared;
  release(&kmem.lock);
  return count;
}

uint64
kcow_copy_count(void)
{
  acquire(&kmem.lock);
  uint64 count = kmem.copies;
  release(&kmem.lock);
  return count;
}

/* 仅在新页分配和数据复制都成功后调用；独占页直接恢复写权限不计作物理复制。 */
void
kcow_record_copy(void)
{
  acquire(&kmem.lock);
  kmem.copies++;
  release(&kmem.lock);
}

/* 启动时用真实物理页检查 1→2→3→2→1→0 的引用变化，验证共享期间原数据未被毒化。
 * 所有检查结束后空闲页与共享页数恢复原值，供正式用户进程继续使用。 */
void
kref_selftest(void)
{
  uint64 free0 = kfreecount(), shared0 = kshared_count();
  uchar *page = kalloc();
  if (!page || kref_get((uint64)page) != 1)
    panic("kref selftest: allocate");
  page[17] = 0x27;
  kref_inc((uint64)page);
  kref_inc((uint64)page);
  if (kref_get((uint64)page) != 3 || kshared_count() != shared0 + 1)
    panic("kref selftest: share");
  kfree(page);
  if (kref_get((uint64)page) != 2 || page[17] != 0x27)
    panic("kref selftest: first release");
  kfree(page);
  if (kref_get((uint64)page) != 1 || page[17] != 0x27 ||
      kshared_count() != shared0)
    panic("kref selftest: second release");
  kfree(page);
  if (kfreecount() != free0 || page[17] != FREE_POISON)
    panic("kref selftest: final release");
  kprintf("KREF SELFTEST PASS\n");
}
