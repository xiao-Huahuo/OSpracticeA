/* 写前日志把一次事务修改的磁盘块固定在缓存中，先持久化日志再写回原位。
 * 日志头落盘是提交点，启动恢复只重放带提交头的事务，log.lock 管理准入与块号表。 */
#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "course_sid.h"
#include "spinlock.h"
#include "fs.h"
#include "buf.h"

#define LOG_PIN_CAP ((LAB6_BUF_SLOTS - 3 < LAB6_LOG_BLOCKS) ? (LAB6_BUF_SLOTS - 3) : LAB6_LOG_BLOCKS)
#define OP_MAX_BLOCKS ((LOG_PIN_CAP < MAXOPBLOCKS) ? LOG_PIN_CAP : MAXOPBLOCKS)

struct logheader {
  int n;
  int block[LAB6_LOG_BLOCKS];
};

static struct {
  struct spinlock lock;
  uint start, size, dev, disksize;
  int outstanding, committing;
  struct logheader lh;
} log;

/* 【WAL 提交标记】日志头保存此次修改的目标块号；n=0 表示没有已提交的待安装日志，非零表示重启后应该重放。 */
static void
write_head(void)
{
  struct buf *b = bread(log.dev, log.start);
  struct logheader *head = (struct logheader *)b->data;
  head->n = log.lh.n;
  for (int i = 0; i < log.lh.n; i++)
    head->block[i] = log.lh.block[i];
  bwrite(b);
  brelse(b);
}

static void
read_head(void)
{
  struct buf *b = bread(log.dev, log.start);
  struct logheader *head = (struct logheader *)b->data;
  if (head->n < 0 || head->n > LAB6_LOG_BLOCKS || head->n >= log.size)
    panic("log: invalid header");
  log.lh.n = head->n;
  for (int i = 0; i < log.lh.n; i++) {
    if (head->block[i] < 0 || (uint)head->block[i] >= log.disksize ||
        ((uint)head->block[i] >= log.start &&
         (uint)head->block[i] < log.start + log.size))
      panic("log: invalid block");
    log.lh.block[i] = head->block[i];
  }
  brelse(b);
}

/* 【Lab6·install_trans / 日志重放】WAL 已提交后，
 * 日志区有完整的新数据，即使断电也能照着它恢复。
 * 逐个从日志区读取新数据，覆盖磁盘原来的块；正常提交还会解除对应的 Cache 固定。 */
/* 【WAL 写回原位】无论正常提交还是崩溃恢复，都会按照日志头记录的目标块号把完整的新块覆盖到原位。 */
static void
install_trans(int recovering)
{
  int half = (log.lh.n + 1) / 2;
  for (int i = 0; i < log.lh.n; i++) {
    struct buf *src = bread(log.dev, log.start + 1 + i);
    struct buf *dst = bread(log.dev, log.lh.block[i]);
    memmove(dst->data, src->data, BSIZE);
    bwrite(dst);
    if (!recovering)
      bunpin(dst);
    brelse(dst);
    brelse(src);
    if (!recovering && i + 1 == half && crash_should_fire(4))
      crash_at(4);
  }
}

static void
recover_from_log(void)
{
  read_head();
  if (log.lh.n > 0) {
    kprintf("lab6: recover_from_log blocks=%d\n", log.lh.n);
    install_trans(1);
    log.lh.n = 0;
    write_head();
  }
}

void
initlog(int dev, struct superblock *sb)
{
  if (sb->nlog != LAB6_LOG_BLOCKS + 1 || sb->logstart + sb->nlog > sb->size ||
      sizeof(struct logheader) > BSIZE)
    panic("log: bad layout");
  initlock(&log.lock, "log");
  log.start = sb->logstart;
  log.size = sb->nlog;
  log.disksize = sb->size;
  log.dev = dev;
  recover_from_log();
}

/* 【WAL 容量控制】日志使用 Cache 保存待提交的新块，begin_op 要限制同时修改的块数，并留出槽位给读盘和日志搬运。 */
void
begin_op(void)
{
  acquire(&log.lock);
  while (log.committing ||
         log.lh.n + (log.outstanding + 1) * OP_MAX_BLOCKS > LOG_PIN_CAP)
    sleep(&log, &log.lock);
  log.outstanding++;
  release(&log.lock);
}

/* 【日志吸收】同一个磁盘块在事务里多次改动，只登记一次块号并固定一次；提交时只需写入它最后的新内容。 */
void
log_write(struct buf *b)
{
  if (!holdingsleep(&b->lock))
    panic("log_write: unlocked");
  acquire(&log.lock);
  if (log.outstanding < 1)
    panic("log_write: outside transaction");
  int i;
  for (i = 0; i < log.lh.n; i++)
    if (log.lh.block[i] == (int)b->blockno)
      break;
  if (i == log.lh.n) {
    if (log.lh.n >= LAB6_LOG_BLOCKS || log.lh.n >= LOG_PIN_CAP)
      panic("too big a transaction");
    log.lh.block[log.lh.n++] = b->blockno;
    bpin(b);
  }
  b->dirty = 1;
  release(&log.lock);
}
// 【Lab6·write_log】因为多块修改不能逐块直接提交，先把 Cache 中的完整新数据逐块保存到磁盘日志区，原位暂时不动。
static void
write_log(void)
{
  int half = (log.lh.n + 1) / 2;
  for (int i = 0; i < log.lh.n; i++) {
    struct buf *src = bread(log.dev, log.lh.block[i]);
    struct buf *dst = bread(log.dev, log.start + 1 + i);
    memmove(dst->data, src->data, BSIZE);
    bwrite(dst);
    brelse(dst);
    brelse(src);
    if (i + 1 == half && crash_should_fire(1))
      crash_at(1);
  }
}

/* 【Lab6·WAL / commit】一次文件操作可能同时改位图、
 * inode 和目录，若只写完一部分就断电，磁盘结构会互相矛盾。
 * 先把全部新块写入磁盘日志区，再写非零日志头宣布提交，之后把数据写回原位，最后清空日志头。 */
/* 【WAL 的关键次序】先把新数据完整写到日志区，才能落盘提交头；提交后即使原位只写了一半，启动时仍能重放。 */
static void
commit(void)
{
  if (log.lh.n == 0)
    return;
  write_log();
  if (crash_should_fire(2))
    crash_at(2);
  write_head();
  if (crash_should_fire(3))
    crash_at(3);
  install_trans(0);
  if (crash_should_fire(5))
    crash_at(5);
  log.lh.n = 0;
  write_head();
}
// 【Lab6·end_op】因为多个文件操作可能共享一个事务，只有最后一个操作结束后才调用 commit；效果是整个事务一起提交。
void
end_op(void)
{
  acquire(&log.lock);
  if (log.outstanding < 1 || log.committing)
    panic("end_op");
  log.outstanding--;
  if (log.outstanding > 0) {
    wakeup(&log);
    release(&log.lock);
    return;
  }
  log.committing = 1;
  release(&log.lock);
  commit();
  acquire(&log.lock);
  log.committing = 0;
  wakeup(&log);
  release(&log.lock);
}

#ifdef LAB6_SELFTEST
/* 在单笔事务中重复写同一空闲测试块，再绕过缓存读取磁盘，检查日志吸收和实际落盘。 */
void
log_selftest(void)
{
  uint block = FSSIZE - 1;
  struct buf *b = bread(ROOTDEV, block);
  uchar original = b->data[1];
  brelse(b);
  begin_op();
  b = bread(ROOTDEV, block);
  for (int i = 0; i < 5; i++) {
    b->data[1] = original + i + 1;
    log_write(b);
  }
  if (log.lh.n != 1)
    panic("log selftest: absorption");
  brelse(b);
  end_op();
  struct buf *probe = kalloc();
  if (!probe)
    panic("log selftest: probe allocation");
  probe->blockno = block;
  virtio_disk_rw(probe, 0);
  if (probe->data[1] != (uchar)(original + 5))
    panic("log selftest: commit");
  kfree(probe);
  begin_op();
  b = bread(ROOTDEV, block);
  b->data[1] = original;
  log_write(b);
  brelse(b);
  end_op();
  kprintf("lab6: log selftest PASS absorption commit\n");
}
#endif
