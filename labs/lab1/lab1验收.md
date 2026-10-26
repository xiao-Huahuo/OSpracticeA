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
