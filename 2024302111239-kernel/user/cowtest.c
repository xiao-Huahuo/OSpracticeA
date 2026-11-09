/* Lab 5 综合验收：通过真实 fork、写缺页、系统调用和回收检查 COW 的用户可见行为。
 * 用 pmc 对照复制数与共享页数，覆盖参数错误、只读页保护、预算告警及睡眠进程终止。 */
#include "kernel/types.h"
#include "kernel/riscv.h"
#include "kernel/course_sid.h"
#include "kernel/param.h"
#include "kernel/syscall.h"
#include "user/user.h"

/* 每个断言都带独立名称；失败立即退出，防止后续输出掩盖最早损坏点。 */
static void
check(int ok, const char *name)
{
  if (!ok) {
    printf("COWTEST FAIL: %s\n", name);
    exit(1);
  }
}

/* 同一堆页反复与子进程共享，子进程先写并退出，父进程再写独占页。
 * 每轮都检查父子内容隔离以及回收后的共享页总数，避免只看一次成功写入。 */
static void
alternating_test(void)
{
  unsigned long long shared0 = pmc(1);
  char *page = sbrk(PGSIZE);
  check(page != SBRK_ERROR, "alternating allocation");
  for (int round = 0; round < 3; round++) {
    page[0] = 20 + round;
    int pid = fork(), status = -1;
    check(pid >= 0, "alternating fork");
    if (pid == 0) {
      if (page[0] != 20 + round)
        exit(1);
      page[0] = 60 + round;
      exit(page[0] == 60 + round ? 0 : 1);
    }
    check(wait(&status) == pid && status == 0 && page[0] == 20 + round,
          "alternating isolation");
    page[0] = 90 + round;
    check(page[0] == 90 + round && pmc(1) == shared0,
          "alternating references");
  }
  check(sbrk(-PGSIZE) != SBRK_ERROR, "alternating release");
  printf("COWTEST alternating PASS\n");
}

/* 三个子进程先等待再写同一初始页，父进程在子进程退出前也写入不同值。
 * 全部回收后共享页数应回到原值，实际测试同时覆盖三路以上共享与写入隔离。 */
static void
multiple_test(void)
{
  unsigned long long shared0 = pmc(1);
  char *page = sbrk(PGSIZE);
  check(page != SBRK_ERROR, "multiple allocation");
  page[0] = 17;
  for (int i = 0; i < 3; i++) {
    int pid = fork();
    check(pid >= 0, "multiple fork");
    if (pid == 0) {
      pause(10);
      if (page[0] != 17)
        exit(1);
      page[0] = 30 + i;
      exit(page[0] == 30 + i ? 0 : 1);
    }
  }
  check(pmc(1) > shared0, "multiple shared pages");
  page[0] = 99;
  for (int i = 0; i < 3; i++) {
    int status = -1;
    check(wait(&status) > 0 && status == 0, "multiple child exit");
  }
  check(page[0] == 99 && pmc(1) == shared0, "multiple references");
  check(sbrk(-PGSIZE) != SBRK_ERROR, "multiple release");
  printf("COWTEST multiple PASS shared=%llu\n", shared0);
}

/* 子进程向只读代码地址写入，父进程核对异常退出码并继续执行后续测试。 */
static void
readonly_test(void)
{
  int pid = fork(), status = 0;
  check(pid >= 0, "readonly fork");
  if (pid == 0) {
    *(volatile char *)0 = 1;
    exit(1);
  }
  check(wait(&status) == pid && status == -1, "readonly trap");
  printf("COWTEST readonly PASS\n");
}

/* 在同一段汇编内完成 fork 与子进程的首次堆写，避免编译器先插入栈写而改变缺页位置。
 * 父进程越过写入，子进程从系统调用返回后直接触碰共享页，供终止语义测试精确观察复制数。 */
static int
fork_then_store(volatile char *page)
{
  register long result asm("a0") = 0;
  register long number asm("a7") = SYS_fork;
  asm volatile("ecall\n"
               "bnez a0, 1f\n"
               "sb zero, 0(%2)\n"
               "1:\n"
               : "+r"(result) : "r"(number), "r"(page) : "memory");
  return (int)result;
}

/* 父进程提高优先级后先请求终止，子进程恢复时的第一条写入触发共享堆页缺页。
 * 学号方案 1 应先完成这一页复制再退出，方案 0 则直接退出且不增加复制数。 */
static void
killed_cow_test(void)
{
  char *page = sbrk(PGSIZE);
  check(page != SBRK_ERROR, "killed COW allocation");
  page[0] = 71;
  check(setickets(1) == 0 && pause(1) == 0, "killed COW setup");
  int pid = fork_then_store(page), status = 0;
  if (pid == 0)
    exit(1);
  check(pid > 0 && setickets(2) == 0, "killed COW fork");
  unsigned long long before = pmc(0);
  check(kill(pid) == 0 && wait(&status) == pid && status == -1,
        "killed COW exit");
  unsigned long long copied = pmc(0) - before;
#if LAB5_KILL_SEMANTICS == 1
  check(copied == 1 && page[0] == 71, "finish COW before exit");
#else
  check(copied == 0 && page[0] == 71, "stop before COW");
#endif
  check(sbrk(-PGSIZE) != SBRK_ERROR, "killed COW release");
  printf("COWTEST killed-cow copies=%llu PASS\n", copied);
}

/* 依次拒绝无效指针、过多参数和超过临时页容量的字符串，失败后当前用户空间仍应可用。
 * 再由子进程执行带参数的课程 echo，验证内核栈装配、参数数量和指针哨兵。 */
static void
exec_test(void)
{
  char *bad[] = { (char *)~0UL, 0 };
  check(exec((char *)~0UL, 0) == -1, "invalid program pointer");
  check(exec("hi", (char **)~0UL) == -1, "invalid argv pointer");
  check(exec("hi", bad) == -1, "invalid argument pointer");
  char *many[MAXARG + 1];
  for (int i = 0; i < MAXARG; i++)
    many[i] = "x";
  many[MAXARG] = 0;
  check(exec("hi", many) == -1, "too many arguments");
  char *longarg = sbrk(PGSIZE);
  check(longarg != SBRK_ERROR, "long argument allocation");
  for (int i = 0; i < PGSIZE - 1; i++)
    longarg[i] = 'x';
  longarg[PGSIZE - 1] = 0;
  char *longargs[] = { "hi", longarg, 0 };
  check(exec("hi", longargs) == -1 && longarg[0] == 'x', "long argument rollback");
  check(sbrk(-PGSIZE) != SBRK_ERROR, "long argument release");

  int pid = fork(), status = -1;
  check(pid >= 0, "argument fork");
  if (pid == 0) {
    char *args[] = { "echo", "alpha", "beta", 0 };
    exec("echo", args);
    exit(1);
  }
  check(wait(&status) == pid && status == 0, "argument exec");
  printf("COWTEST exec PASS\n");
}

/* 让睡眠中的子进程保留共享引用，父进程逐页写入，触发超过学号预算的真实复制。
 * 达到预算后应继续复制；随后终止并回收睡眠子进程，验证唤醒与退出交接。 */
static void
budget_test(void)
{
  int pages = LAB5_COW_BUDGET + 3;
  char *area = sbrk(pages * PGSIZE);
  check(area != SBRK_ERROR, "budget allocation");
  for (int i = 0; i < pages; i++)
    area[i * PGSIZE] = (char)(i & 0x7f);
  unsigned long long before = pmc(0);
  int pid = fork(), status = 0;
  check(pid >= 0, "budget fork");
  if (pid == 0) {
    pause(500);
    exit(1);
  }
  pause(2);
  for (int i = 0; i < pages; i++) {
    check(area[i * PGSIZE] == (char)(i & 0x7f), "budget original data");
    area[i * PGSIZE] ^= 0x55;
  }
  unsigned long long copies = pmc(0) - before;
  check(copies >= LAB5_COW_BUDGET, "budget continued copying");
  check(kill(pid) == 0 && wait(&status) == pid && status == -1,
        "killed sleeping child");
  check(sbrk(-pages * PGSIZE) != SBRK_ERROR, "budget release");
  printf("COWTEST budget pid=%d copies=%llu PASS\n", getpid(), copies);
}

/* 所有场景均通过后检查共享页归零，最后输出统一成功标记。 */
int
main(void)
{
  check(pmc(-1) == ~0ULL, "invalid pmc selector");
  alternating_test();
  multiple_test();
  readonly_test();
  killed_cow_test();
  exec_test();
  budget_test();
  check(pmc(1) == 0, "shared pages reclaimed");
  printf("COWTEST PASS\n");
  exit(0);
}
