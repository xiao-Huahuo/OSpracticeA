/* Lab 6 用户态综合测试：检查文件内容、链接、删除后的打开引用与多级目录。
 * 多次创建并删除跨间接块边界的文件，宿主机测试再核对磁盘位图的回收结果。 */
#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#define DATA_SIZE (16 * 1024)
static char data[DATA_SIZE];
static char readbuf[1024];

/* 任一断言失败立即退出，保留具体名称供现场定位。 */
static void
check(int condition, const char *name)
{
  if (!condition) {
    printf("FSTEST FAIL: %s\n", name);
    exit(1);
  }
}

/* 内容跨越 12 个直接块，读回时逐块比较，检查一级间接映射和文件元数据。 */
static void
file_and_link_test(void)
{
  unlink("fstest-a");
  unlink("fstest-b");
  for (int i = 0; i < DATA_SIZE; i++)
    data[i] = (char)((i * 37 + 7) % 251);
  int fd = open("fstest-a", O_CREATE | O_RDWR | O_TRUNC);
  check(fd >= 0 && write(fd, data, DATA_SIZE) == DATA_SIZE, "large write");
  struct stat st;
  check(fstat(fd, &st) == 0 && st.type == T_FILE && st.size == DATA_SIZE &&
        st.nlink == 1, "file metadata");
  check(fstat(fd, (struct stat *)~0UL) == -1, "invalid stat address");
  check(link("fstest-a", "fstest-b") == 0 && fstat(fd, &st) == 0 &&
        st.nlink == 2, "hard link");
  int reader = open("fstest-b", O_RDONLY);
  check(reader >= 0, "open linked file");
  check(unlink("fstest-a") == 0 && unlink("fstest-b") == 0 &&
        open("fstest-a", O_RDONLY) < 0 && open("fstest-b", O_RDONLY) < 0,
        "unlink names");
  /* 两个名字已删除，仍打开的文件描述符持有 inode，读写须继续可用。 */
  for (int off = 0; off < DATA_SIZE; off += sizeof(readbuf)) {
    check(read(reader, readbuf, sizeof(readbuf)) == sizeof(readbuf) &&
          memcmp(readbuf, data + off, sizeof(readbuf)) == 0, "read after unlink");
  }
  check(write(fd, "tail", 4) == 4 && fstat(fd, &st) == 0 &&
        st.nlink == 0 && st.size == DATA_SIZE + 4, "write after unlink");
  check(close(reader) == 0 && close(fd) == 0, "close deleted file");
  printf("FSTEST file link and indirect PASS\n");
}

/* 路径从当前目录逐级解析，非空目录和点目录项应保留。 */
static void
directory_test(void)
{
  check(mkdir("fstest-dir") == 0 && chdir("fstest-dir") == 0, "mkdir chdir");
  check(mkdir("sub") == 0, "nested mkdir");
  int fd = open("sub/item", O_CREATE | O_RDWR);
  check(fd >= 0 && write(fd, "ok", 2) == 2 && close(fd) == 0, "nested file");
  check(chdir("sub") == 0 && unlink(".") == -1 && unlink("..") == -1,
        "dot directory protection");
  fd = open("../sub/item", O_RDONLY);
  check(fd >= 0 && read(fd, readbuf, 2) == 2 &&
        readbuf[0] == 'o' && readbuf[1] == 'k' && close(fd) == 0, "relative path");
  check(chdir("/") == 0 && unlink("fstest-dir") == -1 &&
        unlink("fstest-dir/sub") == -1, "nonempty directory");
  check(unlink("fstest-dir/sub/item") == 0 && unlink("fstest-dir/sub") == 0 &&
        unlink("fstest-dir") == 0, "directory cleanup");
  printf("FSTEST directories PASS\n");
}

/* 构造格式错误的磁盘程序，验证 exec 失败后旧进程和后续文件事务仍可使用。 */
static void
exec_failure_test(void)
{
  int fd = open("fstest-bin", O_CREATE | O_RDWR | O_TRUNC);
  check(fd >= 0 && write(fd, "bad-elf", 7) == 7 && close(fd) == 0,
        "invalid executable setup");
  char *argv[] = {"fstest-bin", 0};
  check(exec("fstest-bin", argv) == -1, "invalid executable rollback");
  check(unlink("fstest-bin") == 0, "invalid executable cleanup");
  printf("FSTEST exec rollback PASS\n");
}

/* 两次删除超过直接块容量的文件，间接索引块与数据块均由最后一次关闭回收。 */
static void
recycle_test(void)
{
  for (int round = 0; round < 2; round++) {
    int fd = open("fstest-cycle", O_CREATE | O_RDWR | O_TRUNC);
    check(fd >= 0, "recycle create");
    check(write(fd, data, DATA_SIZE) == DATA_SIZE, "recycle write");
    check(close(fd) == 0 && unlink("fstest-cycle") == 0, "recycle unlink");
  }
  printf("FSTEST repeated indirect block reuse PASS\n");
}

int
main(void)
{
  file_and_link_test();
  directory_test();
  exec_failure_test();
  recycle_test();
  printf("FSTEST PASS\n");
  exit(0);
}
