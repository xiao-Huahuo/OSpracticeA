/*
 * Sv39 tables and checked user transfers. Intermediate tables belong to this
 * module; leaf pages belong to the caller. Mapping transactions use one RSW
 * bit on new non-leaves, cleared before returning or freed on rollback.
 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "vmcore.h"
#include "defs.h"

#define PTE_NEW (1UL << 9)
#define LEAF_BITS (PTE_R | PTE_W | PTE_X)
#define PT_ENTRIES (PXMASK + 1)
#define MAXPA (1UL << 56)
static pagetable_t kernel_pagetable;

static pte_t *
walk(pagetable_t table, uint64 va, int allocate)
{
  pte_t *links[2];
  pagetable_t pages[2];
  int used = 0;

  if (va >= MAXVA)
    return 0;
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
      links[used] = pte;
      pages[used++] = next;
      *pte = PA2PTE(next) | PTE_V | PTE_NEW;
      table = next;
    }
  }
  return &table[PX(0, va)];
fail:
  while (used) {
    used--;
    *links[used] = 0;
    sfence_vma();
    kfree(pages[used]);
  }
  return 0;
}

pte_t *
vmwalk(pagetable_t table, uint64 va)
{
  return walk(table, va, 0);
}

/* Visit only the requested range; existing unrelated/empty branches survive. */
static void
mapfinish(pagetable_t table, int level, uint64 base,
          uint64 start, uint64 end, int rollback)
{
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

int
vmmap(pagetable_t table, uint64 va, uint64 pa, uint64 size, int flags)
{
  uint64 done;
  int allowed = LEAF_BITS | PTE_U | PTE_A | PTE_D;

  if ((va | pa | size) & (PGSIZE - 1))
    return -1;
  if (!size || va >= MAXVA || size > MAXVA - va ||
      pa >= MAXPA || size > MAXPA - pa ||
      (flags & ~allowed) || !(flags & (PTE_R | PTE_X)) ||
      ((flags & PTE_W) && !(flags & PTE_R)))
    return -1;
  /* A collision is rejected before any leaf is changed. */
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
  mapfinish(table, 2, 0, va, va + done, done != size);
  sfence_vma();
  return done == size ? 0 : -1;
}

uint64
vmaddr(pagetable_t table, uint64 va, int write)
{
  pte_t *pte = walk(table, va, 0);
  if (pte == 0 || !(*pte & PTE_V) || !(*pte & PTE_U) ||
      !(*pte & (write ? PTE_W : PTE_R)))
    return 0;
  return PTE2PA(*pte) + (va & (PGSIZE - 1));
}

/* Release empty intermediate tables after explicit unmapping. */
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
  prune(table, 2);
}

/* Leaf ownership is settled separately; special trampoline/TF pages survive. */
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

void
vmfree(pagetable_t table)
{
  if (table)
    freewalk(table);
}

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
  if (va < end) {
    vmunmap(table, start, va - start, 1);
    return -1;
  }
  return 0;
}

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

int
copyin(pagetable_t table, void *dst, uint64 src, uint64 count)
{
  return copyuser(table, dst, src, count, 0);
}

int
copyout(pagetable_t table, uint64 dst, const void *src, uint64 count)
{
  return copyuser(table, (void *)src, dst, count, 1);
}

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

void
dump_pagetable(pagetable_t table)
{
  kprintf("DUMP-PAGETABLE begin\n");
  dumpwalk(table, 2, 0);
  kprintf("DUMP-PAGETABLE end\n");
}

pagetable_t
vmkernel(void)
{
  extern char trampoline[], trampoline_end[];
  uint64 tramp_pa = (uint64)trampoline;
  pagetable_t table;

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

uint64
vmsatp(pagetable_t table)
{
  return MAKE_SATP(table);
}

pagetable_t
vmkernel_table(void)
{
  return kernel_pagetable;
}
