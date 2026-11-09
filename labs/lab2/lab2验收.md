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

1. Shell 请求读取键盘时，CPU 记录返回位置并进入内核，跳板代码保存用户寄存器，切换到内核栈。
2. 如果输入缓冲区为空，内核让 Shell 睡眠，CPU 可以运行其他进程。
3. 按键到达后，串口产生中断，内核把字符放入环形缓冲区并唤醒 Shell。
4. Shell 再次运行时，内核把字符交给 Shell，恢复用户现场。Shell 收齐命令后启动相应程序。

### 机理在代码中

赠送的 [trampoline.S](../../2024302111239-kernel/kernel/trampoline.S)与 [proc.h](../../2024302111239-kernel/kernel/proc.h)共同规定寄存器保存区的布局；[trap.c](../../2024302111239-kernel/kernel/trap.c)区分系统调用、设备中断和异常；[syscall.c](../../2024302111239-kernel/kernel/syscall.c)取参数、检查用户地址并分发服务；[console.c](../../2024302111239-kernel/kernel/console.c)维护输入缓冲；[proc.c](../../2024302111239-kernel/kernel/proc.c)启动首个 Shell 并管理进程。

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：`ecall` 和 `sret` 怎样完成一次往返？

涉及文件：`user/usys.pl`、`kernel/syscall.h`、`kernel/riscv.h`、`kernel/trampoline.S`、`kernel/proc.h`、`kernel/trap.c`、`kernel/syscall.c`。

基本回答：用户桩把调用号放在 `a7`、参数放在 `a0`～`a2` 后执行 `ecall`；硬件记录 `sepc/scause/sstatus`，跳板保存寄存器并切到内核环境。`usertrap` 只在系统调用时把返回地址加 4，分发后由 `usertrapret` 和 `userret` 恢复现场，最后 `sret` 回到 U 态下一条指令。

### 第二题：个人输入缓冲区在哪里，改成 8 字节会出现什么？

涉及文件：`kernel/course_sid.h`、`kernel/console.c`、`kernel/trap.c`、`kernel/proc.c`、`kernel/syscall.c`。

基本回答：`course_sid.h` 规定当前容量 128 字节和字符流唤醒；UART 中断把字节写入 `console.c` 的环形缓冲并唤醒读者，`sys_read` 经 `consolegetc` 取走字符，空缓冲时进程睡眠。若容量改成 8，读者来不及消费时第 9 个字节会被丢弃，长命令或连续输入可能缺字。

### 第三题：到哪里指出中断向量切换和系统调用分发？

涉及文件：`kernel/trampoline.S`、`kernel/kernelvec.S`、`kernel/trap.c`、`kernel/syscall.c`、`kernel/syscall.h`、`user/usys.pl`。

基本回答：`trap.c` 的 `trapinit/usertrap` 将 `stvec` 指向 `kernelvec`，`usertrapret` 在返回用户态前切到 `uservec`；`usertrap` 按 `scause` 区分系统调用与设备中断。`syscall.c` 的 `syscall()` 读取 `a7`，按 `syscall.h` 的编号分发并把结果写回 `a0`。
