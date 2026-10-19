/*
 * Single-hart process lifecycle and Lab 3 address-space ownership. Each process owns
 * its user pages, page table, trapframe and kernel stack until wait reaps it.
 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

static struct proc procs[NPROC];
static struct proc *current;
static struct context scheduler_context;
static int nextpid = 1;
static struct proc *initproc;
/* UART publishes a request; only process context traverses and prints tables. */
static int dump_pending;

typedef char trapframe_a0_offset[__builtin_offsetof(struct trapframe, a0) == 112 ? 1 : -1];
typedef char trapframe_t6_offset[__builtin_offsetof(struct trapframe, t6) == 280 ? 1 : -1];

extern uint64 _uprog_table[];

static int
same_name(const char *name, const char *program)
{
  while (*name && *name != '\n' && *name != '\r' && *program) {
    if (*name++ != *program++)
      return 0;
  }
  return (*name == 0 || *name == '\n' || *name == '\r') && *program == 0;
}

static void
free_user_pages(pagetable_t table, uint64 sz)
{
  if (table == 0)
    return;
  vmunmap(table, 0, PGROUNDUP(sz), 1);
  vmfree(table);
}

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

static void
forkret(void)
{
  usertrapret();
}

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
  p->context.ra = (uint64)forkret;
  p->context.sp = (uint64)p->kstack + PGSIZE;
  return p;

fail:
  freeproc(p);
  return 0;
}

/* Parallel ELF metadata preserves the original _uprog_table course ABI. */
struct image_layout {
  const uchar *image;
  uint64 entry, data, size;
};
extern const struct image_layout _uprog_layout[];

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

static pagetable_t
load_image(struct proc *p, const struct image_layout *image, uint64 bytes,
           uint64 *heap)
{
  uint64 stack = PGROUNDUP(image->size) + LAB3_GUARD_PAGES * PGSIZE;
  pagetable_t table = vmuser((uint64)p->trapframe);

  *heap = stack + USERSTACK * PGSIZE;
  if (!table)
    return 0;
  for (uint64 va = 0; va < image->size; va += PGSIZE) {
    uchar *page = kalloc();
    if (!page)
      goto fail;
    uint64 n = va < bytes ? bytes - va : 0;
    if (n > PGSIZE)
      n = PGSIZE;
    /* image is trusted kernel rodata; write before publishing the RX PTE. */
    for (uint64 i = 0; i < n; i++)
      page[i] = image->image[va + i];
    int flags = PTE_U | PTE_R | (va < image->data ? PTE_X : PTE_W);
    if (vmmap(table, va, (uint64)page, PGSIZE, flags) < 0) {
      kfree(page);
      goto fail;
    }
  }
  if (vmalloc(table, stack, *heap, PTE_U | PTE_R | PTE_W) < 0)
    goto fail;
  return table;
fail:
  free_user_pages(table, *heap);
  return 0;
}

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

  /* Commit only after every new mapping exists; old state survives failure. */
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

void
proc_dump_request(void)
{
  dump_pending = 1;
}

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

struct proc *
myproc(void)
{
  return current;
}

void
scheduler(void)
{
  for (;;) {
    intr_on();
    for (int i = 0; i < NPROC; i++) {
      struct proc *p = &procs[i];
      intr_off();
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

void
proc_yield(void)
{
  struct proc *p = current;
  intr_off();
  p->state = RUNNABLE;
  swtch(&p->context, &scheduler_context);
}

void
proc_sleep(void *chan)
{
  struct proc *p = current;
  p->chan = chan;
  p->state = SLEEPING;
  swtch(&p->context, &scheduler_context);
  p->chan = 0;
}

void
proc_wakeup(void *chan)
{
  for (int i = 0; i < NPROC; i++) {
    struct proc *p = &procs[i];
    if (p->state == SLEEPING && p->chan == chan)
      p->state = RUNNABLE;
  }
}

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
  *child->trapframe = *parent->trapframe;
  child->trapframe->a0 = 0;
  child->parent = parent;
  child->state = RUNNABLE;
  return child->pid;

fail:
  freeproc(child);
  return -1;
}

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
        /* Reaping is private; let UART/timer run during large page cleanup. */
        intr_on();
        freeproc(child);
        return pid;
      }
    }
    if (!found) {
      intr_on();
      return -1;
    }
    proc_sleep(parent);
    intr_on();
  }
}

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
  p->xstatus = status;
  p->state = ZOMBIE;
  if (p->parent)
    proc_wakeup(p->parent);
  swtch(&p->context, &scheduler_context);
  for (;;)
    ;
}
