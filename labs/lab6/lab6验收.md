# Lab 6 验收

## 终端操作与输入

```text
cd 2024302111239-kernel
make clean
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
sh> echo hi
sh> fsstress
sh> fstest
sh> crashtest 2
sh> cat crashfile
sh> crashtest 3
sh> cat crashfile
sh> zerocopy
sh> cowpair
sh> memcap
Ctrl+A, x
python3 ../labs/lab6/test_lab6.py
python3 ../labs/lab5/test_lab5.py
python3 ../labs/lab4/test_lab4.py
python3 ../labs/lab3/test_lab3.py
python3 ../labs/lab2/test_lab2.py
python3 ../labs/lab1/test_lab1.py
python3 ../labs/lab3/test_lab3.py --uart
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy LAB6_SELFTEST=1
python3 ../labs/lab6/test_lab6.py --selftest
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy LAB3_SELFTEST=1
python3 ../labs/lab3/test_lab3.py --selftest
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy
```

## 目的与机理

### 实验目的

实现磁盘文件系统，让文件持久保存，让程序从磁盘启动，并在断电后恢复已提交的修改。

### 具体机理

以下代码位置以仓库根目录中的 `2024302111239-kernel/` 为基准。

1. 构建时，`mkfs` 按学号参数生成磁盘镜像，QEMU 把镜像接入虚拟磁盘，内核启动时接通设备寄存器和磁盘中断。（代码：[Makefile](../../2024302111239-kernel/Makefile)，[mkfs/mkfs.c](../../2024302111239-kernel/mkfs/mkfs.c)，[kernel/vm.c:vmkernel](../../2024302111239-kernel/kernel/vm.c)，[kernel/trap.c:devintr](../../2024302111239-kernel/kernel/trap.c)）
2. 首个进程启动后读取超级块并恢复已提交日志，再查找磁盘上的 Shell，按 ELF 程序段装配用户页表与参数栈。（代码：[kernel/proc.c:forkret / proc_exec](../../2024302111239-kernel/kernel/proc.c)，[kernel/fs.c:fsinit / namei](../../2024302111239-kernel/kernel/fs.c)，[kernel/log.c:recover_from_log](../../2024302111239-kernel/kernel/log.c)）
3. 用户访问文件时，内核逐级查找目录，再通过 inode 的直接块或一级间接块定位内容，块缓存按访问频次保留数据。（代码：[kernel/sysfile.c:sys_open](../../2024302111239-kernel/kernel/sysfile.c)，[kernel/fs.c:namex / bmap / readi / writei](../../2024302111239-kernel/kernel/fs.c)，[kernel/bio.c:bget / bread](../../2024302111239-kernel/kernel/bio.c)）
4. 修改文件时，内核先固定被修改的缓存块并写入日志，提交头落盘后再写回原位置。重启时，内核依据日志头决定是否重放。（代码：[kernel/log.c:begin_op / log_write / commit / recover_from_log](../../2024302111239-kernel/kernel/log.c)，[kernel/bio.c:bpin / bunpin](../../2024302111239-kernel/kernel/bio.c)）
5. 删除文件名时，内核先减少硬链接数，已经打开的文件继续保留 inode，最后一个引用关闭后才回收数据块。（代码：[kernel/sysfile.c:sys_unlink](../../2024302111239-kernel/kernel/sysfile.c)，[kernel/file.c:fileclose](../../2024302111239-kernel/kernel/file.c)，[kernel/fs.c:iput / itrunc](../../2024302111239-kernel/kernel/fs.c)）

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：块缓存如何保持磁盘块唯一，并按 LFU 选择淘汰对象？

涉及文件：`kernel/bio.c`，`kernel/buf.h`，`kernel/sleeplock.c`，`kernel/spinlock.c`，`kernel/virtio_disk.c`，`kernel/course_sid.h`。

基本回答：全局自旋锁保护块号与引用数，并记录访问频次，同一块命中时先增加引用，再释放自旋锁并取得块的睡眠锁。未命中时从引用数为零的槽位中选择访问次数最少者，次数相同时选择最早装入者。脏块先按旧块号写盘，写盘期间允许其他进程运行，之后重新检查目标块是否已经装入。

### 第二题：日志在哪里提交，缓存槽位又如何与事务配合？

涉及文件：`kernel/log.c`，`kernel/bio.c`，`kernel/buf.h`，`kernel/file.c`，`kernel/fs.h`，`kernel/course_sid.h`，`kernel/crash.c`。

基本回答：事务先写日志数据，再写入非零日志头，日志头落盘就是提交点，随后写回原位并清空日志头。同一块的多次修改共用一项日志，`bpin` 固定未提交块，避免提前写回原位。当前有 15 个缓存槽位和 31 个日志数据块，准入上限设为 12 个固定块，为读取和提交保留 3 个槽位。

### 第三题：一级间接块如何扩展文件，删除打开的文件后何时回收？

涉及文件：`kernel/fs.h`，`kernel/fs.c`，`kernel/file.h`，`kernel/file.c`，`kernel/sysfile.c`，`kernel/proc.c`。

基本回答：inode 的前 12 项直接指向数据块，第 13 项指向保存 256 个数据块地址的一级间接块，单个文件最多容纳 268 KB。删除目录项后硬链接数减少，打开文件仍持有 inode 引用，最后一次关闭且链接数为零时，内核先释放直接数据块，再释放间接数据块和索引块，最后回收 inode。
