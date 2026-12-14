/* 文件系统调用连接用户描述符、全局文件表和目录事务。
 * 先校验用户参数，再在成对的 begin_op/end_op 内修改磁盘，失败路径归还全部引用。 */
#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "vmcore.h"
#include "param.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"

/* 文件描述符先查本进程表，返回的文件引用由调用线程继续持有。 */
/* 【Lab6·FD / argfd】用户传来的 read(3) 只有整数 3，
 * 本身没有任何文件地址，必须先在当前进程 PCB 中找映射。
 * argfd 检查描述符并查 ofile[] 获得 struct file；fdalloc 则给新打开文件找空余下标返回用户。 */
static int
argfd(int n, int *pfd, struct file **pf)
{
  int fd = argint(n);
  struct file *f;

  if (fd < 0 || fd >= NOFILE || (f = myproc()->ofile[fd]) == 0)
    return -1;
  if (pfd)
    *pfd = fd;
  if (pf)
    *pf = f;
  return 0;
}

/* 在本进程表中认领空槽，成功后由描述符接管文件表引用。 */
static int
fdalloc(struct file *f)
{
  struct proc *p = myproc();

  for (int fd = 0; fd < NOFILE; fd++) {
    if (p->ofile[fd] == 0) {
      p->ofile[fd] = f;
      return fd;
    }
  }
  return -1;
}

/* dup 与原描述符共享文件表项和偏移，新增槽位获得一份引用。 */
uint64
sys_dup(void)
{
  struct file *f;
  int fd;

  if (argfd(0, 0, &f) < 0)
    return -1;
  if ((fd = fdalloc(f)) < 0)
    return -1;
  filedup(f);
  return fd;
}

/* 在取走任何输入前检查描述符、进程地址边界和整段用户缓冲的写权限。 */
uint64
sys_read(void)
{
  struct file *f;
  int n = argint(2);
  uint64 addr = argaddr(1);
  struct proc *p = myproc();
  if (n < 0 || argfd(0, 0, &f) < 0 || !f->readable)
    return -1;
  if (n && (addr >= p->sz || (uint64)n > p->sz - addr ||
            vmcheck(p->pagetable, addr, n, 1) < 0))
    return -1;
  return fileread(f, addr, n);
}

/* 整段用户输入先验证可读，再按设备或普通文件分发写入。 */
uint64
sys_write(void)
{
  struct file *f;
  int n = argint(2);
  uint64 addr = argaddr(1);
  struct proc *p = myproc();
  if (n < 0 || argfd(0, 0, &f) < 0 || !f->writable)
    return -1;
  if (n && (addr >= p->sz || (uint64)n > p->sz - addr ||
            vmcheck(p->pagetable, addr, n, 0) < 0))
    return -1;
  return filewrite(f, addr, n);
}

/* 先清空进程槽位，再归还文件引用，最后一次关闭触发底层 inode 回收。 */
uint64
sys_close(void)
{
  int fd;
  struct file *f;

  if (argfd(0, &fd, &f) < 0)
    return -1;
  myproc()->ofile[fd] = 0;
  fileclose(f);
  return 0;
}

/* 文件元数据在 inode 锁下取得快照，再经过受控复制交给用户。 */
uint64
sys_fstat(void)
{
  struct file *f;
  uint64 st = argaddr(1);

  if (argfd(0, 0, &f) < 0)
    return -1;
  return filestat(f, st);
}

/* 跳过点与双点目录项，其他有效项存在时保留目录。 */
static int
isdirempty(struct inode *dp)
{
  struct dirent de;

  for (uint off = 2 * sizeof(de); off < dp->size; off += sizeof(de)) {
    if (readi(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
      panic("isdirempty: readi");
    if (de.inum != 0)
      return 0;
  }
  return 1;
}

/* 创建流程依次锁父目录和新 inode，任何中途失败都在事务内回收引用与链接。 */
static struct inode *
create(char *path, short type, short major, short minor)
{
  struct inode *ip, *dp;
  char name[DIRSIZ];

  if ((dp = nameiparent(path, name)) == 0)
    return 0;

  ilock(dp);
  if ((ip = dirlookup(dp, name, 0)) != 0) {
    iunlockput(dp);
    ilock(ip);
    if (type == T_FILE && (ip->type == T_FILE || ip->type == T_DEVICE))
      return ip;
    iunlockput(ip);
    return 0;
  }

  if ((ip = ialloc(dp->dev, type)) == 0) {
    iunlockput(dp);
    return 0;
  }

  ilock(ip);
  ip->major = major;
  ip->minor = minor;
  ip->nlink = 1;
  iupdate(ip);

  int parent_linked = 0;
  if (type == T_DIR) {
    if (dirlink(ip, ".", ip->inum) < 0 || dirlink(ip, "..", dp->inum) < 0)
      goto fail;
    dp->nlink++;
    parent_linked = 1;
    iupdate(dp);
  }

  if (dirlink(dp, name, ip->inum) < 0)
    goto fail;

  iunlockput(dp);
  return ip;

fail:
  if (parent_linked) {
    dp->nlink--;
    iupdate(dp);
  }
  ip->nlink = 0;
  iupdate(ip);
  iunlockput(ip);
  iunlockput(dp);
  return 0;
}

/* 【Lab6·硬链接 / nlink】硬链接不是复制文件内容，
 * 而是让新文件名也指向原来的 inode。
 * 事务内找到目标并确认不是目录，增加 nlink，再给新名字创建目录项；失败则撤销链接数变更。 */
/* 【硬链接与事务】创建新目录项和增加原 inode 的 nlink 必须一起成功，否则文件名数量与 inode 记录会不一致。 */
uint64
sys_link(void)
{
  char old[MAXPATH], new[MAXPATH], name[DIRSIZ];
  if (argstr(0, old, sizeof(old)) < 0 || argstr(1, new, sizeof(new)) < 0)
    return -1;
  begin_op();
  struct inode *ip = namei(old);
  if (!ip) {
    end_op();
    return -1;
  }
  ilock(ip);
  if (ip->type == T_DIR) {
    iunlockput(ip);
    end_op();
    return -1;
  }
  ip->nlink++;
  iupdate(ip);
  iunlock(ip);
  /* 目标目录锁和原 inode 锁分开获取，目录创建失败时在同一事务回滚链接数。 */
  struct inode *dp = nameiparent(new, name);
  if (dp) {
    ilock(dp);
    int ok = dp->dev == ip->dev && dirlink(dp, name, ip->inum) == 0;
    iunlockput(dp);
    if (ok) {
      iput(ip);
      end_op();
      return 0;
    }
  }
  ilock(ip);
  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return -1;
}

/* 父目录先加锁，再锁目标 inode，同一事务删除目录项并递减链接数。 */
uint64
sys_unlink(void)
{
  char path[MAXPATH], name[DIRSIZ];
  if (argstr(0, path, sizeof(path)) < 0)
    return -1;
  begin_op();
  struct inode *dp = nameiparent(path, name);
  if (!dp) {
    end_op();
    return -1;
  }
  ilock(dp);
  if (namecmp(name, ".") == 0 || namecmp(name, "..") == 0)
    goto bad_parent;
  uint off;
  struct inode *ip = dirlookup(dp, name, &off);
  if (!ip)
    goto bad_parent;
  ilock(ip);
  if (ip->nlink < 1)
    panic("unlink: nlink");
  if (ip->type == T_DIR && !isdirempty(ip)) {
    iunlockput(ip);
    goto bad_parent;
  }
  /* 删除目录项与递减链接数同属一笔事务，打开的文件继续持有 inode 引用。 */
  struct dirent entry;
  memset(&entry, 0, sizeof(entry));
  if (writei(dp, 0, (uint64)&entry, off, sizeof(entry)) != sizeof(entry))
    panic("unlink: write");
  if (ip->type == T_DIR) {
    dp->nlink--;
    iupdate(dp);
  }
  iunlockput(dp);
  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return 0;
bad_parent:
  iunlockput(dp);
  end_op();
  return -1;
}

/* 【Lab6·open / 文件名到 FD】用户只知道文件名，
 * read 以后却只传 FD，因此 open 必须提前建立这层关系。
 * 按路径查目录项找到 inode，分配 struct file 和 PCB.ofile[] 槽位，设置权限与偏移，返回 FD。 */
/* 【open 引用归属】成功后 struct file 持有 inode，PCB 的 ofile[] 再指向这个文件对象；失败就撤销分配和引用。 */
uint64
sys_open(void)
{
  char path[MAXPATH];
  int mode = argint(1);
  if (argstr(0, path, sizeof(path)) < 0)
    return -1;
  begin_op();
  struct inode *ip;
  if (mode & O_CREATE) {
    ip = create(path, T_FILE, 0, 0);
  } else {
    ip = namei(path);
    if (ip) {
      ilock(ip);
      if (ip->type == T_DIR && mode != O_RDONLY) {
        iunlockput(ip);
        ip = 0;
      }
    }
  }
  if (!ip) {
    end_op();
    return -1;
  }
  if (ip->type == T_DEVICE && (ip->major < 0 || ip->major >= NDEV)) {
    iunlockput(ip);
    end_op();
    return -1;
  }
  struct file *f = filealloc();
  int fd = f ? fdalloc(f) : -1;
  if (fd < 0) {
    if (f)
      fileclose(f);
    iunlockput(ip);
    end_op();
    return -1;
  }
  /* 文件表接管 inode 引用，关闭最后一份文件引用时才交回 iput。 */
  f->type = ip->type == T_DEVICE ? FD_DEVICE : FD_INODE;
  f->ip = ip;
  f->major = ip->major;
  f->off = 0;
  f->readable = !(mode & O_WRONLY);
  f->writable = (mode & O_WRONLY) || (mode & O_RDWR);
  if ((mode & O_TRUNC) && ip->type == T_FILE)
    itrunc(ip);
  iunlock(ip);
  end_op();
  return fd;
}

/* 创建目录后归还临时引用，事务提交负责持久化目录项和链接数。 */
uint64
sys_mkdir(void)
{
  char path[MAXPATH];
  struct inode *ip;

  begin_op();
  if (argstr(0, path, MAXPATH) < 0 || (ip = create(path, T_DIR, 0, 0)) == 0) {
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

/* 设备节点保存主次设备号，实际设备读写仍由文件层根据主设备号分发。 */
uint64
sys_mknod(void)
{
  struct inode *ip;
  char path[MAXPATH];
  int major = argint(1);
  int minor = argint(2);

  begin_op();
  if (argstr(0, path, MAXPATH) < 0 ||
      (ip = create(path, T_DEVICE, major, minor)) == 0) {
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

/* 新目录确认有效后替换 cwd，旧目录引用在同一事务中归还。 */
uint64
sys_chdir(void)
{
  char path[MAXPATH];
  struct inode *ip;
  struct proc *p = myproc();

  begin_op();
  if (argstr(0, path, MAXPATH) < 0 || (ip = namei(path)) == 0) {
    end_op();
    return -1;
  }
  ilock(ip);
  if (ip->type != T_DIR) {
    iunlockput(ip);
    end_op();
    return -1;
  }
  iunlock(ip);
  if (p->cwd)
    iput(p->cwd);
  end_op();
  p->cwd = ip;
  return 0;
}
