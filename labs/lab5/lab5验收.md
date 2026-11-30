# Lab 5 验收

## 终端操作与输入

```text
cd 2024302111239-kernel
make clean
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
sh> echo hi
sh> zerocopy
sh> cowpair
sh> cowtest
sh> bench
sh> badaccess
sh> vmcheck
copyin-ok
sh> memcap
Ctrl+P
Ctrl+A, x
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
Ctrl+A, x
python3 ../labs/lab5/test_lab5.py
python3 ../labs/lab4/test_lab4.py
python3 ../labs/lab3/test_lab3.py
python3 ../labs/lab2/test_lab2.py
python3 ../labs/lab1/test_lab1.py
python3 ../labs/lab3/test_lab3.py --uart
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy LAB3_SELFTEST=1
python3 ../labs/lab3/test_lab3.py --selftest
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy
```

## 目的与机理

### 实验目的

实现写时复制的进程创建、物理页引用计数和程序参数栈，并提供共享页与复制次数统计。

### 具体机理

以下代码位置以仓库根目录中的 `2024302111239-kernel/` 为基准。

1. 创建子进程时，内核先建立共享页表映射，再把父子可写页设为只读并标记写时复制，同时增加物理页引用数。（代码：[kernel/proc.c:proc_fork](../../2024302111239-kernel/kernel/proc.c)、[kernel/vm.c:vmclone](../../2024302111239-kernel/kernel/vm.c)、[kernel/kalloc.c:kref_inc](../../2024302111239-kernel/kernel/kalloc.c)、[kernel/vmcore.h:PTE_COW](../../2024302111239-kernel/kernel/vmcore.h)）
2. 进程写共享页触发缺页后，内核检查地址与权限。多份引用时复制物理页，单份引用时原地恢复写权限，随后刷新地址翻译缓存。（代码：[kernel/trap.c:usertrap](../../2024302111239-kernel/kernel/trap.c)、[kernel/vm.c:cow_alloc](../../2024302111239-kernel/kernel/vm.c)、[kernel/kalloc.c:kref_get、kfree](../../2024302111239-kernel/kernel/kalloc.c)、[kernel/riscv.h:sfence_vma](../../2024302111239-kernel/kernel/riscv.h)）
3. 内核向用户缓冲写数据时先处理写时复制页。进程退出或解除映射时递减引用数，归零后才回收物理页。（代码：[kernel/sysfile.c:sys_read](../../2024302111239-kernel/kernel/sysfile.c)、[kernel/syscall.c:sys_wait](../../2024302111239-kernel/kernel/syscall.c)、[kernel/vm.c:vmcheck、copyout、vmunmap](../../2024302111239-kernel/kernel/vm.c)、[kernel/kalloc.c:kfree](../../2024302111239-kernel/kernel/kalloc.c)、[kernel/proc.c:freeproc](../../2024302111239-kernel/kernel/proc.c)）
4. 执行新程序时，内核先提取参数，再把字符串和对齐的指针数组写入新用户栈，全部完成后切换地址空间并传入参数数量。（代码：[kernel/syscall.c:sys_exec](../../2024302111239-kernel/kernel/syscall.c)、[kernel/proc.c:build_user_stack、proc_exec](../../2024302111239-kernel/kernel/proc.c)、[kernel/trampoline.S:userret](../../2024302111239-kernel/kernel/trampoline.S)）

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：写缺页时，怎样区分合法 COW 页面与只读代码或未映射地址？

涉及文件：`kernel/trap.c`、`kernel/vm.c`、`kernel/vmcore.h`、`kernel/kalloc.c`、`kernel/proc.c`。

基本回答：内核先核对故障地址范围，以及页表项的有效位 V、用户位 U、可读位 R 和 COW 标记。只读代码页缺少 COW 标记，未映射地址没有有效项，二者的写入会被判为非法。合法共享页的引用数大于 1 时先复制，等于 1 时原地恢复写权限，更新页表后刷新 TLB。

### 第二题：为什么要将 trampoline 和 trapframe 排除在 COW 之外？

涉及文件：`kernel/trampoline.S`、`kernel/proc.c`、`kernel/proc.h`、`kernel/vm.c`、`kernel/memlayout.h`。

基本回答：`trampoline` 是各地址空间同址共享的只读跳板，`trapframe` 保存每个进程独立的用户寄存器。用户陷入后，跳板首先执行 `sd ra, 40(a0)` 保存现场，若 trapframe 被设为只读，这条指令会在切换到内核陷阱入口前再次触发写缺页，造成重复陷入。父子若共用可写 trapframe，保存现场时就会互相覆盖。

### 第三题：双核并发时，为什么物理页引用计数需要锁保护？

涉及文件：`kernel/kalloc.c`、`kernel/spinlock.c`、`kernel/spinlock.h`、`kernel/vm.c`。

基本回答：引用数为 1 时，核心 A 先读取 1 准备为新映射增加引用，核心 B 同时读取 1 并减到 0。若 B 先把页回收到空闲池，A 的新映射仍指向该页，就会发生释放后使用。`kmem.lock` 保护引用数与空闲位图，多核还需保护映射建立和引用交接，本项目目前只验证单核。
