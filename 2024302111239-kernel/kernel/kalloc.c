/*
 * Lab 3 physical-page bitmap, owned by boot/process context on the course
 * single hart. Interrupt handlers never allocate. Only bitmap/count updates
 * mask interrupts; page clearing and poisoning happen outside that interval.
 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"

#define RAM_PAGES ((PHYSTOP - KERNBASE) / PGSIZE)
#define WORD_BITS 64
#define FREE_POISON 0xa5
static uint64 available[(RAM_PAGES + WORD_BITS - 1) / WORD_BITS];
static uint64 first_page, page_count, free_count, hint;

static void
invalid_free(void)
{
  kprintf("lab3: invalid physical page release\n");
  for (;;)
    asm volatile("wfi");
}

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

uint64
kfreecount(void)
{
  return free_count;
}

uint64
kpagecount(void)
{
  return page_count;
}

void
kfree(void *page)
{
  uint64 pa = (uint64)page;
  uint64 index, mask;
  int enabled = intr_get();

  if (pa < first_page || (pa - first_page) / PGSIZE >= page_count ||
      (pa & (PGSIZE - 1)))
    invalid_free();
  index = (pa - first_page) / PGSIZE;
  mask = 1UL << (index % WORD_BITS);
  if (available[index / WORD_BITS] & mask)
    invalid_free();
  /* A freed page is still private until the free bit is published. */
  for (uint64 i = 0; i < PGSIZE; i++)
    ((uchar *)page)[i] = FREE_POISON;
  intr_off();
  available[index / WORD_BITS] |= mask;
  if (index / WORD_BITS < hint)
    hint = index / WORD_BITS;
  free_count++;
  if (enabled)
    intr_on();
}

static uint64
select_page(void)
{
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
