/* 块缓存按学号使用 LFU，缓存身份与引用数由全局自旋锁管理。
 * 块数据使用独立睡眠锁，磁盘 I/O 期间释放全局锁，日志用引用固定未提交块。 */
#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "course_sid.h"
#include "spinlock.h"
#include "buf.h"

#if LAB6_REPLACE_POLICY != 3
#error 本实现使用学号规定的 LFU 策略
#endif

static struct {
  struct spinlock lock;
  struct buf buf[LAB6_BUF_SLOTS];
  uint64 clock;
} bcache;

#ifdef LAB6_SELFTEST
static uint disk_reads, dirty_writes;
#endif

void
binit(void)
{
  initlock(&bcache.lock, "bcache");
  for (int i = 0; i < LAB6_BUF_SLOTS; i++)
    initsleeplock(&bcache.buf[i].lock, "buffer");
}

/* 命中时先增加引用再放锁，保证等待睡眠锁期间该槽位仍属于同一磁盘块。 */
static struct buf *
lookup(uint dev, uint blockno)
{
  for (int i = 0; i < LAB6_BUF_SLOTS; i++) {
    struct buf *b = &bcache.buf[i];
    if (b->assigned && b->dev == dev && b->blockno == blockno)
      return b;
  }
  return 0;
}

/* 空槽优先，其余候选只能从 refcnt 为零的槽位选择，访问次数相同时淘汰最早装入者。 */
static struct buf *
victim(void)
{
  struct buf *chosen = 0;
  for (int i = 0; i < LAB6_BUF_SLOTS; i++) {
    struct buf *b = &bcache.buf[i];
    if (b->refcnt)
      continue;
    if (!b->assigned)
      return b;
    if (!chosen || b->freq < chosen->freq ||
        (b->freq == chosen->freq && b->stamp < chosen->stamp))
      chosen = b;
  }
  return chosen;
}

static struct buf *
bget(uint dev, uint blockno)
{
  for (;;) {
    acquire(&bcache.lock);
    struct buf *b = lookup(dev, blockno);
    if (b) {
      b->refcnt++;
      if (b->freq != (uint)-1)
        b->freq++;
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }
    b = victim();
    if (!b)
      panic("bget: no buffers");
    b->refcnt = 1;
    release(&bcache.lock);
    acquiresleep(&b->lock);

    /* 脏旧块先按旧身份同步写回，引用保持为 1，其他访问者可登记引用并等待块锁。 */
    if (b->valid && b->dirty) {
      virtio_disk_rw(b, 1);
      b->dirty = 0;
#ifdef LAB6_SELFTEST
      dirty_writes++;
#endif
    }
    acquire(&bcache.lock);
    /* I/O 期间目标块可能已被另一个执行流装入，旧块也可能增加等待引用。
     * 两种情况都先归还当前槽位再重试，避免重复副本或覆盖等待者的旧块。 */
    if (b->refcnt != 1 || lookup(dev, blockno)) {
      release(&bcache.lock);
      brelse(b);
      continue;
    }
    b->dev = dev;
    b->blockno = blockno;
    b->assigned = 1;
    b->valid = b->dirty = 0;
    b->freq = 1;
    b->stamp = ++bcache.clock;
    release(&bcache.lock);
    return b;
  }
}

struct buf *
bread(uint dev, uint blockno)
{
  struct buf *b = bget(dev, blockno);
  if (!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
#ifdef LAB6_SELFTEST
    disk_reads++;
#endif
  }
  return b;
}

void
bwrite(struct buf *b)
{
  if (!holdingsleep(&b->lock))
    panic("bwrite: unlocked");
  virtio_disk_rw(b, 1);
  b->dirty = 0;
}

void
brelse(struct buf *b)
{
  if (!holdingsleep(&b->lock))
    panic("brelse: unlocked");
  releasesleep(&b->lock);
  acquire(&bcache.lock);
  if (b->refcnt == 0)
    panic("brelse: refcnt");
  b->refcnt--;
  release(&bcache.lock);
}

void
bpin(struct buf *b)
{
  acquire(&bcache.lock);
  b->refcnt++;
  release(&bcache.lock);
}

void
bunpin(struct buf *b)
{
  acquire(&bcache.lock);
  if (b->refcnt == 0)
    panic("bunpin: refcnt");
  b->refcnt--;
  release(&bcache.lock);
}

#ifdef LAB6_SELFTEST
/* 干净镜像尾部尚未分配：验证命中只读一次、LFU 牺牲块选择及脏数据同步写回。 */
void
bio_selftest(void)
{
  struct buf *b = bread(ROOTDEV, FSSIZE - 1);
  brelse(b);
  b = bread(ROOTDEV, FSSIZE - 1);
  brelse(b);
  if (disk_reads != 1)
    panic("bio selftest: hit");
  b = bread(ROOTDEV, FSSIZE - 2);
  uchar original = b->data[0];
  b->data[0] = original ^ 0x5a;
  b->dirty = 1;
  brelse(b);
  for (int i = 3; i <= LAB6_BUF_SLOTS; i++) {
    b = bread(ROOTDEV, FSSIZE - i);
    brelse(b);
  }
  b = bread(ROOTDEV, FSSIZE - LAB6_BUF_SLOTS - 1);
  brelse(b);
  acquire(&bcache.lock);
  int evicted = lookup(ROOTDEV, FSSIZE - 2) == 0;
  release(&bcache.lock);
  if (!evicted || dirty_writes != 1)
    panic("bio selftest: lfu");
  b = bread(ROOTDEV, FSSIZE - 2);
  if (b->data[0] != (uchar)(original ^ 0x5a))
    panic("bio selftest: writeback");
  b->data[0] = original;
  bwrite(b);
  brelse(b);
  kprintf("lab6: bio selftest PASS hit lfu dirty\n");
}
#endif
