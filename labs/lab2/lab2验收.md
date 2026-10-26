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

Lab 1 的内核已经能输出，Lab 2 要让用户程序运行起来，并能安全地请求内核服务。课程要求打通用户态到内核态再返回的全过程，包括寄存器现场、系统调用参数、返回值和错误处理。同时，串口要能接收键盘输入，最终让用户在 QEMU 中操作 Shell。

### 具体机理

用户程序处于权限较低的用户态。它请求读写或进程服务时执行 `ecall`，CPU 记录陷入原因、原来的执行位置和特权状态，然后转入内核。硬件只保存了控制这次跳转所需的信息；用户寄存器还要由跳板代码存入该进程的陷入帧。CPU 刚进入跳板时仍使用用户页表，因此跳板须在切换页表前后都能找到。跳板随后换到进程自己的内核栈，内核才能按系统调用号处理请求。用户陷入与内核执行期间的中断使用不同的保存路径，内核据此切换 `stvec` 指向的入口。

返回时，内核把结果写入保存的现场，再恢复用户寄存器和用户页表。系统调用的返回位置要越过 `ecall` 指令，程序才会从下一条指令继续；时钟中断则保留原位置，使程序接着执行被打断的指令。用户传入的地址同样要先校验，内核才能向该地址读取或写入数据。

键盘走中断路径。UART 收到字符后通知内核，内核把字符放入环形缓冲区；读取进程遇到空缓冲时让出 CPU，有字符到达后再被唤醒。这使 Shell 能等待输入，同时让 CPU 运行其他进程。课程把完整分页安排在 Lab 3；本项目的 Lab 2 为地址 0 的用户程序和高地址跳板先建立了运行所需的最小 Sv39 映射。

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
