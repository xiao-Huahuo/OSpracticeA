# Lab 2 验收

## 终端操作与输入

```text
cd 2024302111239-kernel
make clean
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
sh> hix → Backspace → Enter
sh> hi
sh> badecall
sh> badptr
sh> bufstorm
onx → Backspace → e → Enter
two
three
four
sh> spin
abc
Ctrl+A, x
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
Ctrl+A, x
python3 ../labs/lab2/test_lab2.py
python3 ../labs/lab1/test_lab1.py
```

## 目的与机理

### 实验目的

实现系统调用和串口中断输入，让用户程序与 Shell 能够交互运行。

### 具体机理

以下代码位置以仓库根目录中的 `2024302111239-kernel/` 为基准。

1. Shell 请求读取键盘时，CPU 记录返回位置并进入内核，跳板代码保存用户寄存器，切换到内核栈。（代码：[user/sh.c:main](../../2024302111239-kernel/user/sh.c)、[user/usys.pl:entry](../../2024302111239-kernel/user/usys.pl)、[kernel/trampoline.S:uservec](../../2024302111239-kernel/kernel/trampoline.S)、[kernel/trap.c:usertrap](../../2024302111239-kernel/kernel/trap.c)、[kernel/sysfile.c:sys_read](../../2024302111239-kernel/kernel/sysfile.c)）
2. 如果输入缓冲区为空，内核让 Shell 睡眠，CPU 可以运行其他进程。（代码：[kernel/console.c:consolegetc](../../2024302111239-kernel/kernel/console.c)、[kernel/proc.c:proc_sleep、scheduler](../../2024302111239-kernel/kernel/proc.c)）
3. 按键到达后，串口产生中断，内核把字符放入环形缓冲区并唤醒 Shell。（代码：[kernel/trap.c:devintr](../../2024302111239-kernel/kernel/trap.c)、[kernel/console.c:uartintr](../../2024302111239-kernel/kernel/console.c)、[kernel/proc.c:proc_wakeup](../../2024302111239-kernel/kernel/proc.c)）
4. Shell 再次运行时，内核把字符交给 Shell，恢复用户现场。Shell 收齐命令后启动相应程序。（代码：[kernel/console.c:consolegetc](../../2024302111239-kernel/kernel/console.c)、[kernel/sysfile.c:sys_read](../../2024302111239-kernel/kernel/sysfile.c)、[kernel/trap.c:usertrapret](../../2024302111239-kernel/kernel/trap.c)、[kernel/trampoline.S:userret](../../2024302111239-kernel/kernel/trampoline.S)、[user/sh.c:main](../../2024302111239-kernel/user/sh.c)）

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：`ecall` 和 `sret` 怎样完成一次往返？

涉及文件：`user/usys.pl`、`kernel/syscall.h`、`kernel/riscv.h`、`kernel/trampoline.S`、`kernel/proc.h`、`kernel/trap.c`、`kernel/syscall.c`。

基本回答：用户桩先把调用号放进 `a7`、参数放入 `a0`～`a2`，随后执行 `ecall`。CPU 记录返回位置和陷入原因，跳板保存寄存器并切到内核栈。内核把返回地址加 4，按调用号处理请求并将结果写回 `a0`，再恢复现场，通过 `sret` 回到用户态。

### 第二题：个人输入缓冲区在哪里，改成 8 字节会出现什么？

涉及文件：`kernel/course_sid.h`、`kernel/console.c`、`kernel/trap.c`、`kernel/proc.c`、`kernel/syscall.c`、`kernel/sysfile.c`、`kernel/file.c`。

基本回答：`course_sid.h` 指定 128 字节的环形输入缓冲和逐字符唤醒方式。若容量改为 8 字节，在已有 8 字节尚未读走时，第 9 个字符会因缓冲已满而丢弃，连续输入就会缺字。

### 第三题：到哪里指出中断向量切换和系统调用分发？

涉及文件：`kernel/trampoline.S`、`kernel/kernelvec.S`、`kernel/trap.c`、`kernel/syscall.c`、`kernel/syscall.h`、`user/usys.pl`。

基本回答：内核运行期间，`trap.c` 将陷入入口 `stvec` 指向 `kernelvec`，返回用户态前改为 `uservec`，使两种状态使用各自的现场保存路径。系统调用发生后，`syscall.c` 根据 `a7` 中的编号选择处理函数，再将结果写回 `a0`。
