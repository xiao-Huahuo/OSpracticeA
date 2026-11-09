# Lab 4 验收

## 终端操作与输入

```text
cd 2024302111239-kernel
make clean
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
sh> bench
sh> priority9
Ctrl+P
Ctrl+A, x
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
Ctrl+A, x
python3 ../labs/lab4/test_lab4.py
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

实现进程切换、时钟抢占、休眠唤醒和带老化的优先级调度。

### 具体机理

以下代码位置以仓库根目录中的 `2024302111239-kernel/` 为基准。

1. 时钟中断打断用户程序，CPU 记录返回位置，跳板保存用户寄存器。（代码：[kernel/trap.c:devintr、usertrap](../../2024302111239-kernel/kernel/trap.c)、[kernel/trampoline.S:uservec](../../2024302111239-kernel/kernel/trampoline.S)、[kernel/proc.h:trapframe](../../2024302111239-kernel/kernel/proc.h)）
2. 内核将当前进程设为可运行，保存内核切换现场，再进入调度器自己的栈。（代码：[kernel/proc.c:proc_yield、sched](../../2024302111239-kernel/kernel/proc.c)、[kernel/swtch.S:swtch](../../2024302111239-kernel/kernel/swtch.S)、[kernel/proc.h:context、cpu](../../2024302111239-kernel/kernel/proc.h)）
3. 调度器优先选择高优先级进程并恢复其现场，同优先级进程轮流运行。低优先级进程等待满 8 次时钟中断后临时升档，获得一次运行机会。（代码：[kernel/proc.c:proc_age_runnable、pick_runnable、scheduler](../../2024302111239-kernel/kernel/proc.c)、[kernel/trap.c:devintr](../../2024302111239-kernel/kernel/trap.c)、[kernel/course_sid.h:LAB4_POLICY_ID](../../2024302111239-kernel/kernel/course_sid.h)）
4. 程序需要等待输入时，先检查输入条件，再取得进程锁并登记睡眠。输入到达后，唤醒方也通过进程锁修改状态，避免通知落在登记睡眠之前。（代码：[kernel/console.c:consolegetc、uartintr](../../2024302111239-kernel/kernel/console.c)、[kernel/proc.c:proc_sleep、proc_wakeup](../../2024302111239-kernel/kernel/proc.c)、[kernel/spinlock.c:acquire、release](../../2024302111239-kernel/kernel/spinlock.c)）

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：`swtch` 只保存 14 个寄存器，也没有单独保存 PC，为什么能切换回来？

涉及文件：`kernel/swtch.S`、`kernel/proc.h`、`kernel/proc.c`、`kernel/trampoline.S`。

基本回答：`swtch` 按函数调用约定保存 `s0`～`s11`、栈指针 `sp` 和返回地址 `ra`。恢复 `ra` 后执行 `ret`，CPU 就从上次调用后的地址继续运行。其余调用者保存寄存器由调用方按约定处理，用户态的完整现场另由跳板保存在 trapframe 中。

### 第二题：从 A 的用户态切到 B 的用户态，依次经过哪些栈？

涉及文件：`kernel/trampoline.S`、`kernel/trap.c`、`kernel/proc.c`、`kernel/proc.h`、`kernel/swtch.S`。

基本回答：A 先使用用户栈，陷入后转到 A 的内核栈，再经 `swtch` 进入 CPU 独立的调度器栈。调度器选择 B 后切到 B 的内核栈，最后返回 B 的用户栈。调度器有自己的栈，因此 A 退出后其内核栈仍可回收。

### 第三题：先释放条件锁、后获取进程锁会怎样丢失唤醒？

涉及文件：`kernel/proc.c`、`kernel/console.c`、`kernel/trap.c`、`kernel/spinlock.c`、`kernel/spinlock.h`。

基本回答：A 在输入锁下发现缓冲为空，若先释放输入锁，B 就能在 A 登记睡眠前写入并发出唤醒。A 随后睡下时，这次通知已经过去。当前 `proc_sleep` 先取得 A 的进程锁再释放输入锁，唤醒方也须取得同一把进程锁，因此唤醒能看到 A 的睡眠状态。
