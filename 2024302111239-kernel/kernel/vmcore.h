/* Page ownership, Sv39 mappings and checked user copies. Include types/riscv first. */
#ifndef VMCORE_H
#define VMCORE_H

#define PTE_A (1UL << 6)
#define PTE_D (1UL << 7)

void kinit(uint64 start);
void *kalloc(void);
void kfree(void *page);
uint64 kfreecount(void);
uint64 kpagecount(void);
/* vmmap owns only its intermediate tables; the caller owns mapped pages. */
int vmmap(pagetable_t table, uint64 va, uint64 pa, uint64 size, int flags);
pte_t *vmwalk(pagetable_t table, uint64 va);
uint64 vmaddr(pagetable_t table, uint64 va, int write);
void vmunmap(pagetable_t table, uint64 va, uint64 size, int release);
void vmfree(pagetable_t table);
int vmalloc(pagetable_t table, uint64 start, uint64 end, int flags);
int vmclone(pagetable_t dst, pagetable_t src, uint64 size);
int vmcheck(pagetable_t table, uint64 va, uint64 count, int write);
int copyin(pagetable_t table, void *dst, uint64 src, uint64 count);
int copyout(pagetable_t table, uint64 dst, const void *src, uint64 count);
int copyinstr(pagetable_t table, char *dst, uint64 src, uint64 max);
void dump_pagetable(pagetable_t table);
pagetable_t vmkernel(void);
pagetable_t vmuser(uint64 trapframe);
uint64 vmsatp(pagetable_t table);
pagetable_t vmkernel_table(void);
#ifdef LAB3_SELFTEST
void memtest(void);
#endif

#endif
