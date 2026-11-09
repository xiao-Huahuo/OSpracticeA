# Lab 1 验收

## 终端操作与输入

```text
cd 2024302111239-kernel
make clean
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
Ctrl+A, x
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
Ctrl+A, x
python3 ../labs/lab1/test_lab1.py
```

## 目的与机理

### 实验目的

实现内核启动和串口输出，显示学号与自检信息。

### 具体机理

1. QEMU 把内核镜像装入内存，引导代码把 CPU 交给内核入口。
2. 内核入口清理未初始化的数据，准备运行 C 函数所需的栈。
3. 机器态设置内存访问权限，再让 CPU 进入监管态，也就是内核运行的权限级别。
4. 内核生成学号信息，等待串口准备就绪，再逐字节发送到终端。

### 机理在代码中

[entry.S](../../2024302111239-kernel/kernel/entry.S)准备初始执行环境和栈；[start.c](../../2024302111239-kernel/kernel/start.c)配置特权级、PMP 和返回目标；[main.c](../../2024302111239-kernel/kernel/main.c)生成学号输出；[printf.c](../../2024302111239-kernel/kernel/printf.c)把数字格式化成字符；[console.c](../../2024302111239-kernel/kernel/console.c)负责实际的 UART 字节发送。链接基址由课程预置的 [kernel.ld](../../2024302111239-kernel/kernel/kernel.ld)规定。

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：上电从哪里执行，内核为何放在 `0x80000000`？

涉及文件：`Makefile`、`kernel/kernel.ld`、`kernel/entry.S`、`kernel/memlayout.h`。

基本回答：QEMU virt 先运行 `0x1000` 的引导代码；`-bios none` 不加载外部固件，`-kernel` 指定的 ELF 从 `_entry` 进入。链接基址 `0x80000000` 是此机器的 RAM 起点，入口与后续代码、数据地址都必须落在 RAM 内。

### 第二题：个人首行怎样从学号变成终端上的字？

涉及文件：`kernel/course_sid.h`、`kernel/main.c`、`kernel/printf.c`、`kernel/console.c`、`kernel/memlayout.h`。

基本回答：`course_sid.h` 给出学号与明文协议；`main.c` 计算学号模 97 并调用 `kprintf`，`printf.c` 把数值格式化为字符，`console.c` 经 UART 寄存器逐字节发到终端，末尾换行。

### 第三题：初始栈在哪里，为什么进入 S 态前配置 PMP？

涉及文件：`kernel/course_sid.h`、`kernel/entry.S`、`kernel/kernel.ld`、`kernel/start.c`、`kernel/riscv.h`。

基本回答：`entry.S` 在 BSS 中按学号参数预留 4 KB 栈，把对齐的 `stack0_top` 装入 `sp`；`start.c` 设置 `mstatus.MPP=S`、`mepc=kernel_main` 和 PMP 读写执行权限，再用 `mret` 进入 S 态。缺少 PMP 授权时，S 态连内核首条指令都无法正常读取。
