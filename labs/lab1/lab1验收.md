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

以下代码位置以仓库根目录中的 `2024302111239-kernel/` 为基准。

1. QEMU 把内核镜像装入内存，引导代码把 CPU 交给内核入口。（代码：[Makefile:qemu](../../2024302111239-kernel/Makefile)、[kernel/kernel.ld:_entry](../../2024302111239-kernel/kernel/kernel.ld)、[kernel/entry.S:_entry](../../2024302111239-kernel/kernel/entry.S)）
2. 内核入口清理未初始化的数据，准备运行 C 函数所需的栈。（代码：[kernel/entry.S:_entry、stack0_top](../../2024302111239-kernel/kernel/entry.S)、[kernel/course_sid.h:LAB1_STACK_KB](../../2024302111239-kernel/kernel/course_sid.h)）
3. 机器态设置内存访问权限，再让 CPU 进入监管态，也就是内核运行的权限级别。（代码：[kernel/start.c:start](../../2024302111239-kernel/kernel/start.c)、[kernel/riscv.h:w_pmpcfg0、w_mstatus](../../2024302111239-kernel/kernel/riscv.h)）
4. 内核生成学号信息，等待串口准备就绪，再逐字节发送到终端。（代码：[kernel/course_sid.h:COURSE_SID](../../2024302111239-kernel/kernel/course_sid.h)、[kernel/main.c:kernel_main](../../2024302111239-kernel/kernel/main.c)、[kernel/printf.c:kprintf](../../2024302111239-kernel/kernel/printf.c)、[kernel/console.c:consoleputc](../../2024302111239-kernel/kernel/console.c)）

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：上电从哪里执行，内核为何放在 `0x80000000`？

涉及文件：`Makefile`、`kernel/kernel.ld`、`kernel/entry.S`、`kernel/memlayout.h`。

基本回答：QEMU 的引导 ROM 从 `0x1000` 开始执行，即使使用 `-bios none` 也会运行这段引导代码。链接脚本把内核放在 RAM 起点 `0x80000000`，加载位置与链接地址对应后，CPU 才能从这些地址取到代码和数据。

### 第二题：个人首行怎样从学号变成终端上的字？

涉及文件：`kernel/course_sid.h`、`kernel/main.c`、`kernel/printf.c`、`kernel/console.c`、`kernel/memlayout.h`。

基本回答：内核读取学号并计算除以 97 的余数，格式化函数将学号和余数转换成字符。串口准备好发送后，驱动逐字节写入 UART 寄存器，终端据此显示首行和换行。

### 第三题：初始栈在哪里，为什么进入 S 态前配置 PMP？

涉及文件：`kernel/course_sid.h`、`kernel/entry.S`、`kernel/kernel.ld`、`kernel/start.c`、`kernel/riscv.h`。

基本回答：启动代码在 BSS 中按学号参数预留 4 KB 栈，并把对齐后的栈顶装入 `sp`。进入监管态前，PMP 授予物理地址范围读、写、执行权限，内核随后才能取指并访问 RAM 和 UART。
