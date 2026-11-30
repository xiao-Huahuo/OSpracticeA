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

以下代码位置以仓库根目录中的 `2024302111239-kernel/` 为基准。

1. 内核先把物理内存按 4 KB 分页，用位图记录哪些页可用，分配顺序和额度由学号参数确定。（代码：[kernel/kalloc.c:kinit、select_page、kalloc](../../2024302111239-kernel/kernel/kalloc.c)、[kernel/course_sid.h:LAB3_ALLOC_ORDER、LAB3_MEMCAP_DELTA](../../2024302111239-kernel/kernel/course_sid.h)）
2. 装入进程时，内核分配物理页并建立三级页表，登记虚拟地址到物理页的对应关系，同时设置读、写、执行权限。（代码：[kernel/proc.c:proc_exec、load_elf、load_segment](../../2024302111239-kernel/kernel/proc.c)、[kernel/vm.c:vmalloc、vmmap](../../2024302111239-kernel/kernel/vm.c)、[kernel/riscv.h:PTE_R、PTE_W、PTE_X、PTE_U](../../2024302111239-kernel/kernel/riscv.h)）
3. 程序访问内存时，CPU 按页表翻译地址并检查权限，非法访问会触发异常。（代码：[kernel/riscv.h:MAKE_SATP、PTE_R、PTE_W、PTE_X、PTE_U](../../2024302111239-kernel/kernel/riscv.h)、[kernel/trampoline.S:userret](../../2024302111239-kernel/kernel/trampoline.S)、[kernel/trap.c:usertrap](../../2024302111239-kernel/kernel/trap.c)）
4. 如果分配或映射中途失败，内核撤销本次新增映射，回收本次占用的页和中间页表，保留原有地址空间。（代码：[kernel/vm.c:vmmap、mapfinish、vmalloc](../../2024302111239-kernel/kernel/vm.c)、[kernel/kalloc.c:kfree](../../2024302111239-kernel/kernel/kalloc.c)、[kernel/proc.c:proc_exec、proc_sbrk](../../2024302111239-kernel/kernel/proc.c)）

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：Sv39 页表下，TLB 未命中时需要多少次物理内存访问，如何降低开销？

涉及文件：`kernel/vm.c`、`kernel/riscv.h`。

基本回答：Sv39 使用三级页表，TLB 缓存完整的地址翻译，页表遍历缓存保存中间结果。当两种缓存均未命中时，CPU 先读取三级页表项，再访问目标指令或数据，共需四次物理访存。后续访问命中缓存时，可以减少查表次数。

### 第二题：拆除映射为何先使 PTE 无效再释放物理页，反过来有何安全问题？

涉及文件：`kernel/vm.c`、`kernel/kalloc.c`、`kernel/riscv.h`、`kernel/proc.c`。

基本回答：撤销映射时，内核先清除页表项并刷新本核 TLB，再按引用数处理物理页。若先回收物理页，旧的地址翻译仍可指向已经分给其他进程的页面，造成越权读写。多核环境还须通知其他使用该地址空间的核心刷新 TLB。

### 第三题：`copyin` 与 `memcpy` 的本质区别，直接 `memcpy` 用户指针会怎样？

涉及文件：`kernel/vm.c`、`kernel/vmcore.h`、`kernel/riscv.h`、`kernel/syscall.c`。

基本回答：`copyin` 根据进程页表逐页翻译用户地址，检查地址范围和用户可读权限，再将数据复制到内核。`memcpy` 直接按当前内核地址访问，若用户地址未在内核页表中正确映射，直接使用会触发异常或读到错误位置。
