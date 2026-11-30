/* 文件系统维护磁盘位图、活动 inode 与目录路径，修改必须处于日志事务内。
 * inode 引用由 itable.lock 保护，磁盘字段与文件内容由各 inode 睡眠锁保护。 */
#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "vmcore.h"
#include "param.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "fs.h"
#include "buf.h"
#include "file.h"

#define min(a, b) ((a) < (b) ? (a) : (b))

static struct superblock sb;

/* 超级块从固定的第 1 块读取，数据复制完成后归还缓存引用。 */
static void
readsb(int dev, struct superblock *sbp)
{
  struct buf *bp = bread(dev, 1);
  memmove(sbp, bp->data, sizeof(*sbp));
  brelse(bp);
}

// 初始化文件系统（必须在首个进程的 forkret 上下文中调用，不可在 main 关中断阶段直接调用）。
void
fsinit(int dev)
{
  readsb(dev, &sb);
  if (sb.magic != FSMAGIC)
    panic("invalid file system");
  initlog(dev, &sb);
}

/* 新分配的数据块先清零并登记日志，避免旧文件内容泄露给新文件。 */
static void
bzero(int dev, int bno)
{
  struct buf *bp = bread(dev, bno);
  memset(bp->data, 0, BSIZE);
  log_write(bp);
  brelse(bp);
}

// ---------------- 数据块位图分配与回收 ----------------

/* 位图扫描找到空闲块后在同一事务中登记位图和清零数据块，满盘返回零。 */
static uint
balloc(uint dev)
{
  for (int b = 0; b < (int)sb.size; b += BPB) {
    struct buf *bp = bread(dev, BBLOCK(b, sb));
    for (int bi = 0; bi < BPB && b + bi < (int)sb.size; bi++) {
      int m = 1 << (bi % 8);
      if ((bp->data[bi / 8] & m) == 0) {
        bp->data[bi / 8] |= m;
        log_write(bp);
        brelse(bp);
        bzero(dev, b + bi);
        return b + bi;
      }
    }
    brelse(bp);
  }
  printf("balloc: out of blocks\n");
  return 0;
}

/* 释放块前核对位图原状态，再登记位图变化，重复释放属于内核错误。 */
static void
bfree(int dev, uint b)
{
  struct buf *bp = bread(dev, BBLOCK(b, sb));
  int bi = b % BPB;
  int m = 1 << (bi % 8);
  if ((bp->data[bi / 8] & m) == 0)
    panic("freeing free block");
  bp->data[bi / 8] &= ~m;
  log_write(bp);
  brelse(bp);
}

// ---------------- Inode 缓存、生命周期与块地址映射 ----------------

static struct {
  struct spinlock lock;
  struct inode inode[NINODE];
} itable;

/* 活动 inode 表及各槽的睡眠锁只在启动时初始化一次。 */
void
iinit(void)
{
  initlock(&itable.lock, "itable");
  for (int i = 0; i < NINODE; i++) {
    initsleeplock(&itable.inode[i].lock, "inode");
  }
}
static struct inode *iget(uint dev, uint inum);

/* 磁盘 inode 空槽由类型零标记，初始化后写日志并返回活动引用。 */
struct inode *
ialloc(uint dev, short type)
{
  for (uint inum = 1; inum < sb.ninodes; inum++) {
    struct buf *bp = bread(dev, IBLOCK(inum, sb));
    struct dinode *dip = (struct dinode *)bp->data + inum % IPB;
    if (dip->type == 0) {
      memset(dip, 0, sizeof(*dip));
      dip->type = type;
      log_write(bp);
      brelse(bp);
      return iget(dev, inum);
    }
    brelse(bp);
  }
  printf("ialloc: no inodes\n");
  return 0;
}

/* 调用方持 inode 睡眠锁，将内存字段写入对应磁盘 inode 并登记日志。 */
void
iupdate(struct inode *ip)
{
  struct buf *bp = bread(ip->dev, IBLOCK(ip->inum, sb));
  struct dinode *dip = (struct dinode *)bp->data + ip->inum % IPB;
  dip->type = ip->type;
  dip->major = ip->major;
  dip->minor = ip->minor;
  dip->nlink = ip->nlink;
  dip->size = ip->size;
  memmove(dip->addrs, ip->addrs, sizeof(ip->addrs));
  log_write(bp);
  brelse(bp);
}

/* 表锁确保同一设备和编号只有一个活动 inode，新增或命中都增加引用。 */
static struct inode *
iget(uint dev, uint inum)
{
  struct inode *ip, *empty = 0;

  acquire(&itable.lock);
  for (ip = &itable.inode[0]; ip < &itable.inode[NINODE]; ip++) {
    if (ip->ref > 0 && ip->dev == dev && ip->inum == inum) {
      ip->ref++;
      release(&itable.lock);
      return ip;
    }
    if (empty == 0 && ip->ref == 0)
      empty = ip;
  }

  if (empty == 0)
    panic("iget: no inodes");

  ip = empty;
  ip->dev = dev;
  ip->inum = inum;
  ip->ref = 1;
  ip->valid = 0;
  release(&itable.lock);

  return ip;
}

/* 复制已有内存引用，调用者稍后用 iput 归还。 */
struct inode *
idup(struct inode *ip)
{
  acquire(&itable.lock);
  ip->ref++;
  release(&itable.lock);
  return ip;
}

/* 锁定 inode 并按需从磁盘加载字段，加载完成前其他持有者等待。 */
void
ilock(struct inode *ip)
{
  if (ip == 0 || ip->ref < 1)
    panic("ilock");

  acquiresleep(&ip->lock);
  if (ip->valid == 0) {
    struct buf *bp = bread(ip->dev, IBLOCK(ip->inum, sb));
    struct dinode *dip = (struct dinode *)bp->data + ip->inum % IPB;
    ip->type = dip->type;
    ip->major = dip->major;
    ip->minor = dip->minor;
    ip->nlink = dip->nlink;
    ip->size = dip->size;
    memmove(ip->addrs, dip->addrs, sizeof(ip->addrs));
    brelse(bp);
    ip->valid = 1;
    if (ip->type == 0)
      panic("ilock: no type");
  }
}

/* 归还 inode 睡眠锁，引用本身仍归调用者所有。 */
void
iunlock(struct inode *ip)
{
  if (ip == 0 || !holdingsleep(&ip->lock) || ip->ref < 1)
    panic("iunlock");
  releasesleep(&ip->lock);
}

/* 目录项和打开文件各自持有引用，最后一份引用负责无链接 inode 的磁盘回收。 */
void
iput(struct inode *ip)
{
  /* 最后引用且链接数归零时独占 inode，先释放表锁再截断，避免磁盘等待持自旋锁。 */
  acquire(&itable.lock);
  if (ip->ref < 1)
    panic("iput: refcnt");
  if (ip->ref == 1 && ip->valid && ip->nlink == 0) {
    acquiresleep(&ip->lock);
    release(&itable.lock);
    itrunc(ip);
    ip->type = 0;
    iupdate(ip);
    ip->valid = 0;
    releasesleep(&ip->lock);
    acquire(&itable.lock);
  }
  ip->ref--;
  release(&itable.lock);
}

/* 同时释放字段锁和引用，最后引用的回收仍由 iput 处理。 */
void
iunlockput(struct inode *ip)
{
  iunlock(ip);
  iput(ip);
}

/* 调用者持 inode 锁，地址缺失时分配磁盘块并把间接索引变化记入当前事务。 */
static uint
bmap(struct inode *ip, uint bn)
{
  /* 直接块写在 inode 中，间接块先分配索引页，再为对应槽登记数据块与日志。 */
  if (bn < NDIRECT) {
    if (ip->addrs[bn] == 0)
      ip->addrs[bn] = balloc(ip->dev);
    return ip->addrs[bn];
  }
  bn -= NDIRECT;
  if (bn >= NINDIRECT)
    return 0;
  if (ip->addrs[NDIRECT] == 0) {
    ip->addrs[NDIRECT] = balloc(ip->dev);
    if (ip->addrs[NDIRECT] == 0)
      return 0;
  }
  struct buf *bp = bread(ip->dev, ip->addrs[NDIRECT]);
  uint *entries = (uint *)bp->data;
  if (entries[bn] == 0) {
    entries[bn] = balloc(ip->dev);
    if (entries[bn])
      log_write(bp);
  }
  uint block = entries[bn];
  brelse(bp);
  return block;
}

/* 截断同时清理直接块、间接数据块和索引块，允许无链接文件延迟到最后关闭时调用。 */
void
itrunc(struct inode *ip)
{
  /* 先释放每个数据块，再释放保存间接地址的索引块，最后提交 inode 大小和地址变化。 */
  for (int i = 0; i < NDIRECT; i++) {
    if (ip->addrs[i]) {
      bfree(ip->dev, ip->addrs[i]);
      ip->addrs[i] = 0;
    }
  }
  if (ip->addrs[NDIRECT]) {
    struct buf *bp = bread(ip->dev, ip->addrs[NDIRECT]);
    uint *entries = (uint *)bp->data;
    for (uint i = 0; i < NINDIRECT; i++)
      if (entries[i])
        bfree(ip->dev, entries[i]);
    brelse(bp);
    bfree(ip->dev, ip->addrs[NDIRECT]);
    ip->addrs[NDIRECT] = 0;
  }
  ip->size = 0;
  iupdate(ip);
}

/* 在 inode 锁内制作元数据快照，用户态复制由上层完成。 */
void
stati(struct inode *ip, struct stat *st)
{
  st->dev = ip->dev;
  st->ino = ip->inum;
  st->type = ip->type;
  st->nlink = ip->nlink;
  st->size = ip->size;
}

/* 按块读取文件内容，目标为用户地址时通过 copyout 检查权限及 COW。 */
int
readi(struct inode *ip, int user_dst, uint64 dst, uint off, uint n)
{
  uint tot, m;
  struct buf *bp;

  if (off > ip->size || off + n < off)
    return 0;
  if (off + n > ip->size)
    n = ip->size - off;

  for (tot = 0; tot < n; tot += m, off += m, dst += m) {
    uint addr = bmap(ip, off / BSIZE);
    if (addr == 0)
      break;
    bp = bread(ip->dev, addr);
    m = min(n - tot, BSIZE - off % BSIZE);
    if (user_dst) {
      if (copyout(myproc()->pagetable, dst, (char *)(bp->data + (off % BSIZE)), m) < 0) {
        brelse(bp);
        tot = -1;
        break;
      }
    } else {
      memmove((char *)dst, bp->data + (off % BSIZE), m);
    }
    brelse(bp);
  }
  return (int)tot;
}

/* 按块写入并登记事务，用户数据经 copyin 读取，最后持久化 inode 大小。 */
int
writei(struct inode *ip, int user_src, uint64 src, uint off, uint n)
{
  uint tot, m;
  struct buf *bp;

  if (off > ip->size || off + n < off)
    return -1;
  if (off + n > MAXFILE * BSIZE)
    return -1;

  for (tot = 0; tot < n; tot += m, off += m, src += m) {
    uint addr = bmap(ip, off / BSIZE);
    if (addr == 0)
      break;
    bp = bread(ip->dev, addr);
    m = min(n - tot, BSIZE - off % BSIZE);
    if (user_src) {
      if (copyin(myproc()->pagetable, (char *)(bp->data + (off % BSIZE)), src, m) < 0) {
        brelse(bp);
        break;
      }
    } else {
      memmove(bp->data + (off % BSIZE), (char *)src, m);
    }
    log_write(bp);
    brelse(bp);
  }

  if (off > ip->size)
    ip->size = off;

  iupdate(ip);
  return (int)tot;
}

// ---------------- 目录查找、链接与路径解析 ----------------

/* 目录名最多比较 DIRSIZ 字节，恰好填满时无需尾零。 */
int
namecmp(const char *s, const char *t)
{
  uint n = DIRSIZ;
  while (n > 0 && *s && *s == *t) {
    n--;
    s++;
    t++;
  }
  if (n == 0)
    return 0;
  return (uchar)*s - (uchar)*t;
}

/* 在已锁定的目录中查找固定长度名字，返回的新 inode 只有引用，尚未上锁。 */
struct inode *
dirlookup(struct inode *dp, char *name, uint *poff)
{
  if (dp->type != T_DIR)
    panic("dirlookup: not directory");
  struct dirent entry;
  for (uint off = 0; off < dp->size; off += sizeof(entry)) {
    if (readi(dp, 0, (uint64)&entry, off, sizeof(entry)) != sizeof(entry))
      panic("dirlookup: read");
    if (entry.inum && namecmp(name, entry.name) == 0) {
      if (poff)
        *poff = off;
      return iget(dp->dev, entry.inum);
    }
  }
  return 0;
}

int
dirlink(struct inode *dp, char *name, uint inum)
{
  /* 父目录锁由调用方持有，先排除重名，再复用空目录项或追加新项。 */
  struct inode *existing = dirlookup(dp, name, 0);
  if (existing) {
    iput(existing);
    return -1;
  }
  struct dirent entry;
  uint off;
  for (off = 0; off < dp->size; off += sizeof(entry)) {
    if (readi(dp, 0, (uint64)&entry, off, sizeof(entry)) != sizeof(entry))
      panic("dirlink: read");
    if (entry.inum == 0)
      break;
  }
  memset(&entry, 0, sizeof(entry));
  for (int i = 0; i < DIRSIZ && name[i]; i++)
    entry.name[i] = name[i];
  entry.inum = inum;
  return writei(dp, 0, (uint64)&entry, off, sizeof(entry)) == sizeof(entry) ? 0 : -1;
}

/* 跳过斜杠并提取一个路径分量，下一轮从剩余路径继续。 */
static char *
skipelem(char *path, char *name)
{
  while (*path == '/')
    path++;
  if (*path == 0)
    return 0;
  char *s = path;
  while (*path != '/' && *path != 0)
    path++;
  int len = path - s;
  if (len >= DIRSIZ)
    memmove(name, s, DIRSIZ);
  else {
    memmove(name, s, len);
    name[len] = 0;
  }
  while (*path == '/')
    path++;
  return path;
}

/* 逐级持有当前目录的锁，进入下一层前释放旧锁和引用，避免同时锁住多级目录。 */
static struct inode *
namex(char *path, int nameiparent, char *name)
{
  /* 绝对路径从根目录开始，相对路径从 cwd 开始，每次离开父目录都归还其引用。 */
  struct inode *ip = (*path == '/' || !myproc()->cwd) ?
                     iget(ROOTDEV, ROOTINO) : idup(myproc()->cwd);
  while ((path = skipelem(path, name)) != 0) {
    ilock(ip);
    if (ip->type != T_DIR) {
      iunlockput(ip);
      return 0;
    }
    if (nameiparent && *path == 0) {
      iunlock(ip);
      return ip;
    }
    struct inode *next = dirlookup(ip, name, 0);
    iunlockput(ip);
    if (!next)
      return 0;
    ip = next;
  }
  if (nameiparent) {
    iput(ip);
    return 0;
  }
  return ip;
}

struct inode *
namei(char *path)
{
  char name[DIRSIZ];
  return namex(path, 0, name);
}

struct inode *
nameiparent(char *path, char *name)
{
  return namex(path, 1, name);
}
