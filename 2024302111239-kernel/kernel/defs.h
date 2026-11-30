/* 启动、串口和陷阱模块共享的函数声明；头文件约定调用方式，具体实现保留在各自 C 文件。
 * 启动初始化仅由 boot hart 调用，UART 收发接口分别服务普通输出、读取进程与中断处理路径。 */
#ifndef LAB1_DEFS_H
#define LAB1_DEFS_H

struct spinlock;
struct sleeplock;
struct buf;
struct superblock;
struct inode;
struct file;
struct stat;

/* 课程磁盘驱动沿用 printf、sleep、wakeup 名称，分别接入已有输出和进程等待机制。 */
#define printf kprintf
void initlock(struct spinlock *lock, const char *name);
void acquire(struct spinlock *lock);
void release(struct spinlock *lock);
int holding(struct spinlock *lock);
void push_off(void);
void pop_off(void);
void sleep(void *chan, struct spinlock *lock);
void wakeup(void *chan);
void *kalloc(void);
void kfree(void *page);
void *memset(void *dst, int value, uint count);
void *memmove(void *dst, const void *src, uint count);
int argint(int index);
uint64 argaddr(int index);
int argstr(int index, char *dst, uint64 max);

/* 磁盘与缓存接口：返回的缓存块持有睡眠锁，调用者须用 brelse 归还引用。 */
void virtio_disk_init(void);
void virtio_disk_rw(struct buf *b, int write);
void virtio_disk_intr(void);
void initsleeplock(struct sleeplock *lk, char *name);
void acquiresleep(struct sleeplock *lk);
void releasesleep(struct sleeplock *lk);
int holdingsleep(struct sleeplock *lk);
void binit(void);
struct buf *bread(uint dev, uint blockno);
void bwrite(struct buf *b);
void brelse(struct buf *b);
void bpin(struct buf *b);
void bunpin(struct buf *b);
#ifdef LAB6_SELFTEST
void bio_selftest(void);
void log_selftest(void);
#endif
void initlog(int dev, struct superblock *sb);
void begin_op(void);
void end_op(void);
void log_write(struct buf *b);
int crash_should_fire(int stage);
void crash_at(int stage);
uint64 sys_crash_at(void);

/* inode 调用区分引用和睡眠锁：namei 返回引用，ilock 后方可访问磁盘字段。 */
void iinit(void);
void fsinit(int dev);
struct inode *ialloc(uint dev, short type);
struct inode *idup(struct inode *ip);
void ilock(struct inode *ip);
void iunlock(struct inode *ip);
void iput(struct inode *ip);
void iunlockput(struct inode *ip);
void iupdate(struct inode *ip);
void itrunc(struct inode *ip);
void stati(struct inode *ip, struct stat *st);
int readi(struct inode *ip, int user_dst, uint64 dst, uint off, uint n);
int writei(struct inode *ip, int user_src, uint64 src, uint off, uint n);
int namecmp(const char *a, const char *b);
struct inode *dirlookup(struct inode *dp, char *name, uint *off);
int dirlink(struct inode *dp, char *name, uint inum);
struct inode *namei(char *path);
struct inode *nameiparent(char *path, char *name);

void fileinit(void);
struct file *filealloc(void);
struct file *filedup(struct file *f);
void fileclose(struct file *f);
int filestat(struct file *f, uint64 addr);
int fileread(struct file *f, uint64 addr, int n);
int filewrite(struct file *f, uint64 addr, int n);
uint64 sys_read(void);
uint64 sys_write(void);
uint64 sys_open(void);
uint64 sys_close(void);
uint64 sys_fstat(void);
uint64 sys_dup(void);
uint64 sys_link(void);
uint64 sys_unlink(void);
uint64 sys_mkdir(void);
uint64 sys_chdir(void);
uint64 sys_mknod(void);

/* kernel_main 进入本轮初始化与调度；consoleinit 开启接收，consoleputc 同步发一个字节。
 * consolegetc(block) 空缓冲可阻塞或返回 -1，kprintf 在统一发送接口上实现格式转换。 */
void kernel_main(void);
void consoleputc(int c);
void consoleinit(void);
int consolegetc(int block);
int consoleread(uint64 dst, int count);
int consolewrite(uint64 src, int count);
void kprintf(const char *format, ...);
void panic(const char *reason) __attribute__((noreturn));
/* trapinit 安装内核向量并配置外部/时钟中断，uartintr 是由设备中断分发调用的接收入口。
 * 声明中不传进程指针，当前进程与缓冲状态由各模块按自己的单 hart 协议管理。 */
void trapinit(void);
void uartintr(void);
int tick_sleep(int count);

/* 分配器同时维护每个物理页的引用数和 COW 观测值；增减、读取都经过同一把锁。 */
void kref_inc(uint64 pa);
uint64 kref_get(uint64 pa);
uint64 kshared_count(void);
uint64 kcow_copy_count(void);
void kcow_record_copy(void);
void kref_selftest(void);

#endif
