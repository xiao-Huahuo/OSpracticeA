/* User-mode Lab 3 boundary checks; stdin supplies one cross-page read line. */
#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/memlayout.h"
#include "kernel/course_sid.h"
#include "user/user.h"

static volatile int shared = 17;

static void
check(int ok, const char *name)
{
  if (!ok) {
    printf("VMCHECK FAIL: %s\n", name);
    exit(1);
  }
}

static void
guards(void)
{
  for (int page = 1; page <= LAB3_GUARD_PAGES; page++) {
    for (int write = 0; write < 2; write++) {
      int pid = fork(), status = 0;
      check(pid >= 0, "guard fork");
      if (pid == 0) {
        volatile char *guard = (char *)(PGROUNDDOWN(r_sp()) - page * PGSIZE);
        if (write)
          *guard = 1;
        else
          shared = *guard;
        exit(0);
      }
      check(wait(&status) == pid && status != 0, "stack guard termination");
    }
  }
  printf("VMCHECK guards PASS\n");
}

static void
isolation(void)
{
  int pid = fork(), status;
  check(pid >= 0, "isolation fork");
  if (pid == 0) {
    shared = 33;
    exit(shared == 33 ? 0 : 1);
  }
  check(wait(&status) == pid && status == 0 && shared == 17, "fork isolation");
  printf("VMCHECK isolation PASS\n");
}

static void
copies(void)
{
  char *base = sbrk(2 * PGSIZE);
  check(base != SBRK_ERROR, "sbrk two pages");
  for (int i = 0; i < 2 * PGSIZE; i++)
    check(base[i] == 0, "new pages zeroed");
  char *cross = base + PGSIZE - 5;
  const char *message = "CROSS-PAGE-WRITE\n";
  memmove(cross, message, strlen(message));
  check(write(1, cross, strlen(message)) == strlen(message), "cross-page copyin");
  printf("VMCHECK read ready\n");
  check(read(0, cross, 64) == 10 && memcmp(cross, "copyin-ok\n", 10) == 0,
        "cross-page copyout");
  check(read(0, (void *)0, 1) == -1, "copyout refuses code");
  check(write(1, base + 2 * PGSIZE - 2, 4) == -1, "write past break");
  check(read(0, (void *)TRAPFRAME, 1) == -1, "supervisor page");
  check(write(1, (void *)(~0UL - 1), 4) == -1, "wrapped address");
  check(read(0, (void *)MAXVA, 0) == 0, "zero length");
  cross = base + PGSIZE - 1;
  memmove(cross, "hi", 3);
  int pid = fork(), status;
  check(pid >= 0, "cross-string fork");
  if (pid == 0) {
    exec(cross, 0);
    exit(1);
  }
  check(wait(&status) == pid && status == 0, "cross-page copyinstr");
  check(exec("missing-program", 0) == -1 && shared == 17, "failed exec retained state");
  char *end = sbrk(0);
  check(sbrk(PHYSTOP - KERNBASE) == SBRK_ERROR && sbrk(0) == end &&
        base[0] == 0, "OOM preserves break and existing pages");
  check(sbrk(-1) == end && sbrk(0) == end - 1, "partial-page shrink");
  check(sbrk(-(2 * PGSIZE - 1)) == end - 1 && sbrk(0) == base, "full shrink");
  check(sbrk(-1) == SBRK_ERROR && sbrk(-2147483647 - 1) == SBRK_ERROR,
        "shrink below heap");
  check(sbrk(2 * PGSIZE) == base, "regrow");
  for (int i = 0; i < 2 * PGSIZE; i++)
    check(base[i] == 0, "recycled pages zeroed");
  check(sbrk(-2 * PGSIZE) != SBRK_ERROR, "regrow cleanup");
  printf("VMCHECK copies and sbrk PASS\n");
}

int
main(void)
{
  guards();
  isolation();
  copies();
  printf("VMCHECK PASS\n");
  exit(0);
}
