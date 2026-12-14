/* 【Lab2·hi 用户程序】Shell fork 出子进程后由 exec 进入这个程序；它打印自己的 PID 后 exit，用来验证用户态与系统调用能否完整运行。
 * 用途:验证"内嵌程序表 → exec → U 态运行 → 系统调用返回"全链路。
 */
#include "kernel/types.h"
#include "user/user.h"

int main(void) {
  printf("hi: user program running, pid=%d\n", getpid());
  exit(0);
}
