/* 全局文件表承载文件引用和共享偏移，设备读写经主设备号转发。
 * 表锁保护引用数，inode 睡眠锁保护文件内容与偏移，磁盘写入按日志预算拆分。 */
#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "vmcore.h"
#include "param.h"
#include "fs.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "file.h"
#include "stat.h"
#include "proc.h"
#include "course_sid.h"

#define LOG_PIN_CAP   ((LAB6_BUF_SLOTS - 3 < LAB6_LOG_BLOCKS) ? (LAB6_BUF_SLOTS - 3) : LAB6_LOG_BLOCKS)
#define OP_MAX_BLOCKS ((LOG_PIN_CAP < MAXOPBLOCKS) ? LOG_PIN_CAP : MAXOPBLOCKS)

struct devsw devsw[NDEV];

static struct {
  struct spinlock lock;
  struct file file[NFILE];
} ftable;

static int
console_dev_read(int user_dst, uint64 dst, int n)
{
  (void)user_dst;
  return consoleread(dst, n);
}

static int
console_dev_write(int user_src, uint64 src, int n)
{
  (void)user_src;
  return consolewrite(src, n);
}

void
fileinit(void)
{
  initlock(&ftable.lock, "ftable");
  devsw[CONSOLE].read = console_dev_read;
  devsw[CONSOLE].write = console_dev_write;
}

// 在全局打开文件表中分配一个空闲槽位（ref = 1）。
struct file *
filealloc(void)
{
  struct file *f;

  acquire(&ftable.lock);
  for (f = ftable.file; f < ftable.file + NFILE; f++) {
    if (f->ref == 0) {
      f->ref = 1;
      release(&ftable.lock);
      return f;
    }
  }
  release(&ftable.lock);
  return 0;
}

// 递增文件结构体 f 的引用计数。
struct file *
filedup(struct file *f)
{
  acquire(&ftable.lock);
  if (f->ref < 1)
    panic("filedup");
  f->ref++;
  release(&ftable.lock);
  return f;
}

// 关闭文件 f（递减引用计数，归零时在事务内调用 iput 释放底层 inode）。
void
fileclose(struct file *f)
{
  struct file ff;

  acquire(&ftable.lock);
  if (f->ref < 1)
    panic("fileclose");
  if (--f->ref > 0) {
    release(&ftable.lock);
    return;
  }
  ff = *f;
  f->ref = 0;
  f->type = FD_NONE;
  release(&ftable.lock);

  if (ff.type == FD_INODE || (ff.type == FD_DEVICE && ff.ip != 0)) {
    begin_op();
    iput(ff.ip);
    end_op();
  }
}

// 获取文件 f 的元数据并拷出至用户态虚拟地址 addr。
int
filestat(struct file *f, uint64 addr)
{
  struct proc *p = myproc();
  struct stat st;

  if (f->type == FD_INODE || (f->type == FD_DEVICE && f->ip != 0)) {
    ilock(f->ip);
    stati(f->ip, &st);
    iunlock(f->ip);
    if (copyout(p->pagetable, addr, (char *)&st, sizeof(st)) < 0)
      return -1;
    return 0;
  }
  return -1;
}

/* 【Lab6·fileread / inode】系统调用层从 FD 找到 struct file 后，
 * 这里才真正根据文件类型选择读取路径。
 * 设备文件走设备驱动；普通文件取 inode 并调用 readi，根据读取量更新该打开文件的偏移。 */
// 【fileread】普通文件调用 readi 读取 inode 的数据，设备文件直接交给设备驱动；两种路径都使用已经打开的文件对象。
int
fileread(struct file *f, uint64 addr, int n)
{
  int r = 0;

  if (f->readable == 0)
    return -1;

  if (f->type == FD_DEVICE) {
    if (f->major < 0 || f->major >= NDEV || !devsw[f->major].read)
      return -1;
    r = devsw[f->major].read(1, addr, n);
  } else if (f->type == FD_INODE) {
    ilock(f->ip);
    if ((r = readi(f->ip, 1, addr, f->off, n)) > 0)
      f->off += r;
    iunlock(f->ip);
  } else {
    panic("fileread");
  }

  return r;
}

// 向文件 f 写入来自用户虚拟地址 addr 的 n 字节数据。
// 当 LAB6_BUF_SLOTS == 8（OP_MAX_BLOCKS == 5）时，单笔子事务按块边界切分，至多修改 4 个磁盘块。
/* 每个子事务在 inode 锁下计算实际块边界，减少固定块数量并保护共享文件偏移。 */
int
filewrite(struct file *f, uint64 addr, int n)
{
  if (!f->writable)
    return -1;
  if (f->type == FD_DEVICE) {
    if (f->major < 0 || f->major >= NDEV || !devsw[f->major].write)
      return -1;
    return devsw[f->major].write(1, addr, n);
  }
  if (f->type != FD_INODE)
    panic("filewrite: type");
  int max = ((OP_MAX_BLOCKS - 4) / 2) * BSIZE;
  int done = 0;
  while (done < n) {
    begin_op();
    ilock(f->ip);
    int part = n - done;
    int limit = max > 0 ? max : BSIZE - (f->off % BSIZE);
    if (part > limit)
      part = limit;
    int written = writei(f->ip, 1, addr + done, f->off, part);
    if (written > 0)
      f->off += written;
    iunlock(f->ip);
    end_op();
    if (written != part)
      return -1;
    done += written;
  }
  return done;
}
