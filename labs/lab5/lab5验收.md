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

1. 创建子进程时，内核先建立共享页表映射，再把父子可写页设为只读并标记写时复制，同时增加物理页引用数。
2. 进程写共享页触发缺页后，内核检查地址与权限。多份引用时复制物理页，单份引用时原地恢复写权限，随后刷新地址翻译缓存。
3. 内核向用户缓冲写数据时先处理写时复制页。进程退出或解除映射时递减引用数，归零后才回收物理页。
4. 执行新程序时，内核先提取参数，再把字符串和对齐的指针数组写入新用户栈，全部完成后切换地址空间并传入参数数量。

### 机理在代码中

[kalloc.c](../../2024302111239-kernel/kernel/kalloc.c)维护引用数与统计，[vm.c](../../2024302111239-kernel/kernel/vm.c)建立共享映射、处理写缺页和受控拷贝，[trap.c](../../2024302111239-kernel/kernel/trap.c)区分写缺页与非法访问。[syscall.c](../../2024302111239-kernel/kernel/syscall.c)提取用户参数，[proc.c](../../2024302111239-kernel/kernel/proc.c)装配参数栈，设置参数数量和数组地址。

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：写缺页时，怎样区分合法 COW 页面与只读代码或未映射地址？

涉及文件：`kernel/trap.c`、`kernel/vm.c`、`kernel/vmcore.h`、`kernel/kalloc.c`、`kernel/proc.c`。

基本回答：先检查地址范围和页表项的有效位、用户位，再检查 COW 标记。原本只读的代码页没有 COW 标记，未映射页也无法通过检查。合法共享页在引用数大于 1 时复制，降到 1 后原地恢复写权限，更新页表后刷新 TLB。

### 第二题：为什么要将 trampoline 和 trapframe 排除在 COW 之外？

涉及文件：`kernel/trampoline.S`、`kernel/proc.c`、`kernel/proc.h`、`kernel/vm.c`、`kernel/memlayout.h`。

基本回答：跳板是各地址空间同址共享的只读指令页，trapframe 则是每个进程独立的内核可写现场。若 trapframe 被错误设为只读，用户陷入后第一条保存寄存器的 `sd ra, 40(a0)` 就会再次触发写缺页。若父子共用可写 trapframe，双方保存的用户现场会互相覆盖。

### 第三题：双核并发时，为什么物理页引用计数需要锁保护？

涉及文件：`kernel/kalloc.c`、`kernel/spinlock.c`、`kernel/spinlock.h`、`kernel/vm.c`。

基本回答：两个核心同时读取引用数 2 并各自减 1，再依次写回 1，已经无人使用的页便无法回收。引用增加与释放交错时，计数错误还会让仍被使用的页提前回到空闲池。当前分配器用同一把锁保护引用数与空闲位图，本轮运行和验证范围为单核。
