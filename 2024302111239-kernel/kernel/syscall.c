/*
 * Lab 2 system-call ABI. User addresses are translated and checked before
 * kernel access; unknown and unsupported calls return -1 to the caller.
 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "syscall.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

#define WRITE_CHUNK 128

static uint64
argraw(int index)
{
  struct trapframe *tf = myproc()->trapframe;
  switch (index) {
  case 0: return tf->a0;
  case 1: return tf->a1;
  case 2: return tf->a2;
  default: return 0;
  }
}

static int
argint(int index)
{
  return (int)argraw(index);
}

static uint64
argaddr(int index)
{
  return argraw(index);
}

static int
argstr(int index, char *dst, uint64 max)
{
  return copyinstr(myproc()->pagetable, dst, argaddr(index), max);
}

static int
sys_read(void)
{
  uint64 addr = argaddr(1);
  int count = argint(2);
  struct proc *p = myproc();
  int used = 0;

  if (argint(0) != 0 || count < 0)
    return -1;
  if (count == 0)
    return 0;
  if (addr >= p->sz || (uint64)count > p->sz - addr)
    return -1;
  if (vmcheck(p->pagetable, addr, count, 1) < 0)
    return -1;

  /* Single-byte readers keep stream delivery; bulk reads finish a line. */
  while (used < count) {
    int c = consolegetc(1);
    char ch;
    if (c < 0)
      break;
    if (count > 1 && (c == '\b' || c == '\x7f')) {
      if (used > 0)
        used--;
      continue;
    }
    ch = (char)c;
    if (copyout(p->pagetable, addr + used, &ch, 1) < 0)
      return -1;
    used++;
    if (ch == '\n')
      break;
  }
  return used;
}

static int
sys_write(void)
{
  uint64 addr = argaddr(1);
  int count = argint(2);
  struct proc *p = myproc();

  if ((argint(0) != 1 && argint(0) != 2) || count < 0)
    return -1;
  if (count == 0)
    return 0;
  if (addr >= p->sz || (uint64)count > p->sz - addr)
    return -1;
  if (vmcheck(p->pagetable, addr, count, 0) < 0)
    return -1;
  char buffer[WRITE_CHUNK];
  for (int used = 0; used < count;) {
    int n = count - used;
    if (n > sizeof(buffer))
      n = sizeof(buffer);
    if (copyin(p->pagetable, buffer, addr + used, n) < 0)
      return -1;
    for (int i = 0; i < n; i++)
      consoleputc(buffer[i]);
    used += n;
  }
  return count;
}

static int
sys_exec(void)
{
  char name[MAXPATH];
  if (argstr(0, name, sizeof(name)) < 0)
    return -1;
  return proc_exec(myproc(), name);
}

static int
sys_wait(void)
{
  uint64 va = argaddr(0);
  int status, pid;

  if (va && vmcheck(myproc()->pagetable, va, sizeof(status), 1) < 0)
    return -1;
  pid = proc_wait(va ? &status : 0);
  if (pid > 0 && va && copyout(myproc()->pagetable, va, &status, sizeof(status)) < 0)
    return -1;
  return pid;
}

void
syscall(void)
{
  struct proc *p = myproc();
  uint64 result = (uint64)-1;

  switch (p->trapframe->a7) {
  case SYS_fork: result = proc_fork(); break;
  case SYS_exit: proc_exit(argint(0));
  case SYS_wait: result = sys_wait(); break;
  case SYS_read: result = sys_read(); break;
  case SYS_exec: result = sys_exec(); break;
  case SYS_getpid: result = p->pid; break;
  case SYS_sbrk: result = proc_sbrk(argint(0)); break;
  case SYS_write: result = sys_write(); break;
  default: break;
  }
  p->trapframe->a0 = result;
}
