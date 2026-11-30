/* 一个槽位对应一个磁盘块，身份、引用数和 LFU 计数受 bcache.lock 保护。
 * data、valid 与 dirty 由本块睡眠锁保护，disk 由 VirtIO 驱动在设备锁下维护。 */
#ifndef LAB6_BUF_H
#define LAB6_BUF_H

#include "sleeplock.h"
#include "fs.h"

struct buf {
  int valid, disk, dirty, assigned;
  uint dev, blockno, refcnt, freq;
  uint64 stamp;
  struct sleeplock lock;
  uchar data[BSIZE];
};

#endif
