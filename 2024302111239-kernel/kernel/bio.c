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

/* 【Cache 命中】查到磁盘块后先给槽位增加引用，再释放全局锁去等单块睡眠锁；否则等待过程中槽位可能被 LFU 淘汰。 */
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

/* 【Lab6·LFU / victim】只有 15 个 Cache 槽位，
 * 新磁盘块读入时若没有空槽，就必须决定覆盖哪一块。
 * 先排除 refcnt>0 的正在使用或被 WAL 固定的块，再选访问次数最低者；同频则选最早装入的。 */
/* 【LFU 选择顺序】空槽可直接使用；只有缓存满了才按访问次数与装入时间挑牺牲块，WAL 固定的块绝不参与。 */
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

/* 【Lab6·bget / 缓存唯一性】多个进程可能同时读同一磁盘块，
 * Cache 必须避免为同一个块建立两份副本。
 * 先持 bcache.lock 查找；命中加引用再取单块睡眠锁，未命中才尝试选槽，脏块先写回并重新查重。 */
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

    /* 【脏块淘汰】被选中的旧块若已经修改，直接覆盖会丢数据；必须先按旧块号写回磁盘，才能把槽位交给新块。 */
    if (b->valid && b->dirty) {
      virtio_disk_rw(b, 1);
      b->dirty = 0;
#ifdef LAB6_SELFTEST
      dirty_writes++;
#endif
    }
    acquire(&bcache.lock);
    /* 【Cache 重新检查】写回脏块要暂时放开全局锁；这段时间其他进程可能已加载新块，或开始等待旧块。
     * 重新拿锁确认槽位仍可复用，若情况变化就放弃本轮选择，避免出现重复缓存或覆盖等待者。 */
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

/* 【Lab6·bread / Cache 读盘】inode 已经给出块号，
 * 但直接每次访问磁盘太慢，因此先检查这个块是否已缓存。
 * bget 确定唯一缓存槽并锁住数据；valid=0 才让 VirtIO 真正读盘，随后把缓存数据交给调用者。 */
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
