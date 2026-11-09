# Lab 3 验收

## 终端操作与输入

```text
cd 2024302111239-kernel
make clean
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
Ctrl+P
sh> badaccess
sh> vmcheck
copyin-ok
Ctrl+P
sh> memcap
Ctrl+P
sh> memcap
sh> bgspin
sh> hi
Ctrl+A, x
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
Ctrl+A, x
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

实现物理内存分配、虚拟地址映射、进程内存隔离和失败回滚。

### 具体机理

1. 内核先把物理内存按 4 KB 分页，用位图记录哪些页可用，分配顺序和额度由学号参数确定。
2. 装入进程时，内核分配物理页并建立三级页表，登记虚拟地址到物理页的对应关系，同时设置读、写、执行权限。
3. 程序访问内存时，CPU 按页表翻译地址并检查权限，非法访问会触发异常。
4. 如果分配或映射中途失败，内核撤销本次新增映射，回收本次占用的页和中间页表，保留原有地址空间。

### 机理在代码中

[kalloc.c](../../2024302111239-kernel/kernel/kalloc.c)管物理页与配额；[vm.c](../../2024302111239-kernel/kernel/vm.c)管页表遍历、映射、撤销、权限检查、受控拷贝和页表输出；[proc.c](../../2024302111239-kernel/kernel/proc.c)把独立地址空间接到进程的创建、程序替换和堆扩展上；[syscall.c](../../2024302111239-kernel/kernel/syscall.c)处理相应用户请求。

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：Sv39 页表下，TLB 未命中时需要多少次物理内存访问，如何降低开销？

涉及文件：`kernel/vm.c`、`kernel/riscv.h`。

基本回答：三级页表和页表遍历缓存都未命中时，读取三级 PTE 需要三次物理访存，再访问目标指令或数据一次，共四次。TLB 缓存完整翻译，页表遍历缓存保留中间级结果，可减少后续访存。

### 第二题：拆除映射为何先使 PTE 无效再释放物理页，反过来有何安全问题？

涉及文件：`kernel/vm.c`、`kernel/kalloc.c`、`kernel/riscv.h`、`kernel/proc.c`。

基本回答：`vmunmap` 先清 PTE、刷新本 hart 的 TLB，再通过 `kfree` 归还物理页；否则旧映射仍可访问已分给新所有者的页，造成越权读写。多核时还须让其他使用该地址空间的 hart 完成 TLB 失效。

### 第三题：`copyin` 与 `memcpy` 的本质区别，直接 `memcpy` 用户指针会怎样？

涉及文件：`kernel/vm.c`、`kernel/vmcore.h`、`kernel/riscv.h`、`kernel/syscall.c`。

基本回答：`copyin` 按进程页表逐页翻译用户虚拟地址，检查范围及 `U/R` 权限，无效地址返回 `-1`；`memcpy` 只把指针当作当前内核地址直接访问。直接传入用户地址可能碰到未映射页、误读内核映射或触发内核异常。
