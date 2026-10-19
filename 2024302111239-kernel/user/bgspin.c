/* Run the unchanged gifted spin while sh resumes for concurrency acceptance. */
#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int pid = fork();
  if (pid < 0) {
    printf("BGSPIN FAIL\n");
    exit(1);
  }
  if (pid == 0) {
    exec("spin", 0);
    exit(1);
  }
  printf("BGSPIN pid=%d\n", pid);
  exit(0);
}
