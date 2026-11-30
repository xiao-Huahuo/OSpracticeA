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

/* 日志头占一个物理块，磁盘上的非零 n 表示日志数据可供恢复重放。 */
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

/* 回放或正常安装均从日志数据区复制到原位，只有正常事务持有 bpin 引用。 */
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

/* 至少保留三个未固定槽位供查询和提交搬运，等待者在当前事务释放预算后重查。 */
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

/* 同块重复写只保留一项和一次固定，调用者仍须持该块睡眠锁。 */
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

/* 四步依次写日志数据、写提交头、安装原位块、清空日志头，断电点位于各步之间或中途。 */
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
