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

Lab 3 要让内核决定每个程序可以访问哪块内存，以及允许怎样访问。每个进程需要独立地址空间；代码、数据和栈要有相应权限，越界访问要被拦下。实验还考查资源耗尽时的行为：建立映射、复制进程或替换程序失败后，旧进程仍能运行，本次申请的内存须得到回收。页表输出用于核对实际映射与 Lab 0 的地址空间图。

### 具体机理

内核先以 4 KB 为单位管理物理页，并按学号参数限定分配顺序和可用额度。有了物理页，才能建立 Sv39 三级页表。程序发出的虚拟地址被拆成三级索引和页内偏移；硬件逐级找到页表项，取得物理页后再访问数据。页表项中的读、写、执行和用户权限位负责阻止越权访问。保护页保留地址区间，却不给用户可用的映射，程序碰到它便触发异常。

用户传给系统调用的指针只是一个虚拟地址数值。内核按目标进程的页表逐页翻译、检查权限，然后搬运数据，才能在地址跨页或指向非法区域时给出受控错误。修改映射后还要刷新本核的地址翻译缓存，以免 CPU 沿用旧结果。

内存操作通常跨越多页。若在建立某一页时分配失败，内核须清除本次已经建立的映射，并归还新申请的中间页表。进程操作沿用这个先准备、再交付的原则：`fork` 为子进程逐页复制用户内存；`exec` 先备好完整的新空间，再替换旧空间；堆增长采用即时分配，申请时就取得物理页并建立映射。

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
