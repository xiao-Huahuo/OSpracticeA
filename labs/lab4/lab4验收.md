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

## 三个问题（文件路径相对于 `2024302111239-kernel/`）

### 第一题：`swtch` 只保存 14 个寄存器，也没有单独保存 PC，为什么能切换回来？

涉及文件：`kernel/swtch.S`、`kernel/proc.h`、`kernel/proc.c`、`kernel/trampoline.S`。

基本回答：`swtch` 是普通函数调用，按 ABI 只需保存 `ra`、`sp`、`s0`～`s11`；`ra` 已记录调用后的继续位置，换入时恢复它并执行 `ret` 就回到该位置。用户态的完整现场由跳板保存进 trapframe；若在 `swtch` 再存 31 个寄存器，会重复工作并增加每次切换的访存。

### 第二题：从 A 的用户态切到 B 的用户态，依次经过哪些栈？

涉及文件：`kernel/trampoline.S`、`kernel/trap.c`、`kernel/proc.c`、`kernel/proc.h`、`kernel/swtch.S`。

基本回答：A 先用用户栈，陷入后跳板换到 A 的内核栈；`sched` 经 `swtch` 转到 CPU 的调度器栈。调度器再经 `swtch` 进入 B 的内核栈，最后由 `userret/sret` 恢复 B 的用户栈；调度器栈独立于 A，A 退出并被回收时仍能安全运行。

### 第三题：先释放条件锁、后获取进程锁会怎样丢失唤醒？

涉及文件：`kernel/proc.c`、`kernel/console.c`、`kernel/trap.c`、`kernel/spinlock.c`、`kernel/spinlock.h`。

基本回答：A 检查输入为空后若先释放输入锁，B 可写入字符并发出唤醒，此时 A 尚未标为 `SLEEPING`；A 随后睡下，通知已经过去。当前 `proc_sleep` 先取得 A 的 `p->lock` 再释放条件锁，`proc_wakeup` 持同一进程锁改状态，因此唤醒者能看到 A 已登记的睡眠状态。
