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

/* 【Lab6·bzero / 新块清零】分配到的磁盘块可能仍存放旧文件内容，
 * 新文件不能直接看到这些残留数据。
 * 先 bread 取得该块，在 Cache 中清零，再用 log_write 把修改加入本次 WAL 事务。 */
/* 【bzero 为什么存在】磁盘分配器把空闲块给新文件时，里面可能残留旧内容，先清零才能保证新文件从干净状态开始。 */
static void
bzero(int dev, int bno)
{
  struct buf *bp = bread(dev, bno);
  memset(bp->data, 0, BSIZE);
  log_write(bp);
  brelse(bp);
}

// ---------------- 数据块位图分配与回收 ----------------

/* 【Lab6·balloc / 磁盘位图】创建文件或扩展文件需要新磁盘块，
 * 内核必须知道哪一个 1KB 块还空闲。
 * bread 读取位图块，扫描每一位找到 0 后改为 1，log_write 登记修改，再清零新块并返回块号。 */
/* 【balloc 与 WAL】位图置 1 和新块清零都属于同一次文件修改，必须登记日志，不能仅靠改内存就算分配完成。 */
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

/* 【Lab6·bfree / 磁盘回收】删除文件、
 * 释放数据块时，要让以后创建的文件能够重新使用这个磁盘块。
 * 找到负责该块的位图，把原本表示占用的位清零并通过 WAL 登记；重复释放视为错误。 */
/* 【bfree】释放时必须先确认这块真的处于已分配状态，再清零位图并登记 WAL，防止同一个块被重复释放。 */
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

/* 【Lab6·bmap / 直接与间接索引】readi 只有“文件第几个数据块”，
 * 但 VirtIO 需要真正的磁盘块号。
 * 前 12 块直接查 inode.addrs；再往后通过第 13 项找到间接索引块，从其中的地址数组查块号。 */
/* 【bmap】若文件增长到此前没有分配过的逻辑块，bmap 会申请磁盘块并更新 inode 或间接索引，而非只做查找。 */
static uint
bmap(struct inode *ip, uint bn)
{
  /* 【bmap 两级查找】逻辑块号小于 12 直接从 inode 取块号；更大的块号先读间接索引块，再取其中保存的数据块号。 */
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

/* 【Lab6·readi / 文件数据读取】已经通过 FD 找到 inode 后，
 * 必须按文件偏移找到数据所在的磁盘块。
 * 循环计算块号与块内偏移，调用 bmap、bread 取得数据，用户目标由 copyout 复制并检查权限。 */
/* 【readi 到用户空间】读取文件先由 bmap 找块号、bread 找 Cache，最后由 copyout 把数据放入用户缓冲区。 */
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
/* 【Lab6·目录项 / dirlookup】用户给 open 的是文件名，
 * 而 inode 只有编号，内核需要一个名字到编号的索引。
 * 目录本身存放一组 dirent，逐个比较文件名，命中后取出 inum 并获取对应 inode 引用。 */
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

/* 【Lab6·路径解析 / namex】open 接受 /home/a.txt 这样的多级路径，
 * 不能只在根目录查一次文件名。
 * 绝对路径从根目录出发，相对路径从 cwd 出发，逐级用 dirlookup 找目录项直到得到目标 inode。 */
/* 【路径逐级查找】从根目录或当前工作目录起步，每次查一个文件名分量，进入下一层前释放上层的锁和引用。 */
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
