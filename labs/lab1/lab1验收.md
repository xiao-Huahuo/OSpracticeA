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

Lab 1 从课程给出的内核骨架出发，要求把“镜像被加载”推进到“内核主函数能够运行”。学号首行和格式化自检是这条启动路径的可见结果。实验还要解释链接地址与实际加载位置如何对应、C 函数进入前栈从哪里来，以及监管态为何有权访问 RAM 和串口；构建与 Git 起点也须固定，供后续实验继续开发和回归。

### 具体机理

QEMU 先把内核镜像装入 RAM，再把执行权交给镜像入口。CPU 此时还缺少 C 函数依赖的运行环境：栈指针需要指向有效内存，未初始化数据区需要清零，额外的硬件线程也要停在约定位置。完成这些准备，启动代码才能安全地调用 C 函数。

机器态随后配置进入监管态所需的内存权限与返回地址。PMP 是物理内存保护设置，它决定监管态能否从内核 RAM 取指、读写数据和访问 UART；配置完成后，`mret` 才把 CPU 交给内核主函数。Lab 1 阶段使用 Bare 地址模式，访问物理地址。打印时，内核先查询 UART 是否准备好接收字节，准备好才写入发送寄存器；学号余数则先由最小格式化器转换成字符。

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
