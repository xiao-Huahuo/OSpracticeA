/*
 * Real allocator/VM failure tests, enabled only by LAB3_SELFTEST. Runs in
 * boot process context after kernel paging, before interrupts or user tasks.
 * Held pages form a private chain and are returned after each failure case.
 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

static void *held;

static void
check(int ok, const char *name)
{
  if (!ok) {
    kprintf("MEMTEST FAIL: %s\n", name);
    for (;;)
      asm volatile("wfi");
  }
}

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

static void
restore(void)
{
  while (held) {
    void *page = held;
    held = *(void **)page;
    kfree(page);
  }
}

static void
allocator_test(void)
{
  extern char kernel_end[];
  uint64 before = kfreecount(), last = 0, allocated = 0;
  uchar *page;
  check(kpagecount() == (PHYSTOP - PGROUNDUP((uint64)kernel_end)) / PGSIZE -
        LAB3_MEMCAP_DELTA, "physical quota");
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
  page = kalloc();
  page[17] = 23;
  kfree(page);
  check(page[17] == 0xa5, "freed-page poison");
  page = kalloc();
  check(page[17] == 0, "reallocated page zero");
  kfree(page);
  kprintf("MEMTEST allocator PASS pages=%lu\n", allocated);
}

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
  /* An empty branch that predates the transaction must also survive. */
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
  consume(2);
  check(vmclone(dst, src, 3 * PGSIZE) == -1 && kfreecount() == 2,
        "clone OOM rollback");
  restore();
  check(vmclone(dst, src, 3 * PGSIZE) == 0, "clone success");
  check(PTE2PA(*vmwalk(dst, 0)) != (uint64)a &&
        !(*vmwalk(dst, 0) & PTE_W), "clone isolation and permissions");
  check(vmaddr(dst, PGSIZE, 0) == 0, "clone skips guard hole");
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
  consume(3);
  check(proc_exec(&p, "hi") == -1 && kfreecount() == 3, "exec OOM rollback");
  check(p.pagetable == old && p.sz == PGSIZE && p.trapframe->epc == 123,
        "exec preserves original process");
  restore();
  check(kfreecount() == before, "exec page conservation");
  vmunmap(p.pagetable, 0, PGSIZE, 1);
  vmfree(p.pagetable);
  kfree(p.trapframe);
  kprintf("MEMTEST exec rollback PASS\n");
}

void
memtest(void)
{
  uint64 before = kfreecount();
  allocator_test();
  mapping_test();
  copy_clone_test();
  copy_boundary_test();
  exec_failure_test();
  check(kfreecount() == before, "all tests conserve physical pages");
  kprintf("MEMTEST PASS free=%lu managed=%lu\n", before, kpagecount());
}
