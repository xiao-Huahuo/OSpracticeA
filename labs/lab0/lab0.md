# Lab 0：`echo hi` 从输入到退出

Lab 0 以三张图验收，采用仓库根目录下的 `xv6-riscv/` 参考内核：Shell 等待输入 `echo hi`，子进程输出 `hi` 和换行，随后 Shell 回收子进程。三张图分别给出执行顺序、`exec` 后的数据结构截面、一次时钟中断；检查范围以[实验说明书](./lab0-实验说明书-学生版.docx)为准。下文所有源码路径都从仓库根目录起算。

## 图 1：命令怎样运行

[查看时序图](./01-echo命令生命周期.png)｜[编辑图源](./01-echo命令生命周期.puml)

1. Shell 的 `getcmd` 调用 `gets`，`gets` 每次用 `read(0, &c, 1)` 取一个字符。系统调用经过 `ecall → uservec → usertrap → syscall → sys_read → fileread → consoleread`，CPU 从 U 态进入 S 态，栈从 Shell 用户栈换成 Shell 内核栈。输入缓冲为空时，`consoleread` 持有 `cons.lock` 检查条件，登记等待通道 `&cons.r`，释放锁后调用 `sleep`；Shell 进入 `SLEEPING`，`sched` 切到调度器栈。

2. UART 收到键盘字符后，经 `uartintr → consoleintr` 回显并写入控制台缓冲。`consoleintr` 持有 `cons.lock`；收到回车时公布整行并以 `wakeup(&cons.r)` 唤醒 Shell，Shell 变为 `RUNNABLE`。先登记等待再释放 `cons.lock`，使这段交接中的回车也能被唤醒逻辑看见。调度器重新选中 Shell 后，`read` 把 `echo hi\n` 交给 `gets`。

3. Shell 解析命令并调用 `fork`。`kfork` 复制用户内存和现场，在子进程 trapframe 中把返回值 `a0` 设为 0；父进程得到子 PID，然后进入 `wait → kwait` 等待。此图选取父进程已睡眠、子进程随后得到 CPU 的执行顺序；进程切换短暂持有 `p->lock`，调度器运行在自己的栈上。

4. 子进程的 `runcmd` 调用 `exec("echo", ["echo", "hi"])`。`kexec` 通过 `namei` 找到文件，再用 `readi → bread` 读取 ELF，缓存未命中时由 `virtio_disk_rw` 从磁盘取块。内核建立新的用户页表与用户栈，把 `trapframe->epc` 改为用户入口 `start`、`sp` 改为新栈顶，再释放旧页表。子进程继续用原 PID、`parent` 和打开的文件描述符；返回 U 态后先运行 `start`，再由它调用 `echo.main`。

5. `echo.c` 对 `hi` 和换行分别调用一次 `write(1, ...)`。两次输出都沿 `sys_write → filewrite → consolewrite → uartwrite` 到 UART；`uartwrite` 用的是发送睡眠锁 `tx_lock`，这条输出路径没有持有控制台输入的自旋锁。echo 随后调用 `exit(0)`；`kexit` 关闭它的文件引用、将进程标为 `ZOMBIE` 并唤醒 Shell，`kwait` 回收子进程，Shell 回到下一次读命令。

图中的系统调用和用户返回只经过 U 态与 S 态。用户代码使用用户栈，陷入后的内核代码使用该进程的内核栈，`sched` 之后使用调度器栈；`cons.lock`、`p->lock` 是自旋锁，发送用的 `tx_lock` 是睡眠锁。主要源码是 `xv6-riscv/user/sh.c`、`xv6-riscv/user/ulib.c`、`xv6-riscv/user/echo.c`、`xv6-riscv/kernel/console.c`、`xv6-riscv/kernel/proc.c`、`xv6-riscv/kernel/file.c` 和 `xv6-riscv/kernel/uart.c`。

## 图 2：`exec` 完成时还保留什么

[查看数据结构图](./02-exec后核心数据结构快照.png)｜[编辑图源](./02-exec后核心数据结构快照.puml)

截面固定在子进程 `kexec` 成功后、`sret` 返回用户态前。沿图 1 的执行顺序，Shell 已在 `kwait` 等 echo，`init` 已在 `wait` 等 Shell；这使三个进程的状态都有确定值。

| 进程 | 此刻的 `state` 与 `parent` | `pagetable`、`sz` 与 `ofile` |
| --- | --- | --- |
| `init` | `SLEEPING`，没有父进程 | 自己的页表和大小；`ofile[0..2]` 连着控制台 |
| Shell | `SLEEPING`，父进程为 `init` | 原来的 Shell 页表和大小；标准输入、输出、错误仍指向控制台 |
| echo | `RUNNING`，父进程为 Shell | 新页表 `PT_echo`；`sz` 包含新映像、保护页和用户栈；`ofile[0..2]` 从 Shell 继承 |

`PT_echo` 是 Sv39 三级页表，查找路径为 L2 根表 → L1 → L0。低地址的 ELF 代码页为可读、可执行、用户可访问，数据页为可读、可写、用户可访问；`kexec` 在用户栈下方留一页 guard，并清掉它的 `PTE_U`。参考树的 `USERSTACK=1`、`PGSIZE=4096`，所以 guard 位于 `[sz-8192, sz-4096)`，用户栈位于 `[sz-4096, sz)`；堆从 `sz` 往上增长，在此截面尚未分配。

高地址两页有固定用途：`TRAPFRAME=[MAXVA-8192, MAXVA-4096)`，权限为内核读写、无 `PTE_U`；`TRAMPOLINE=[MAXVA-4096, MAXVA)`，权限为内核读执行、无 `PTE_U`。`MAXVA=0x4000000000`，两页起点分别是 `0x3fffffe000` 和 `0x3ffffff000`。前一页指向 echo 自己的 trapframe，后一页与其他进程共用同一跳板物理页。

标准输出的引用链是 `Shell.ofile[1] / echo.ofile[1] → 同一个 struct file → 控制台 inode（T_DEVICE）`；文件的 `major=CONSOLE` 选择 `devsw[CONSOLE].write`，再进入 `consolewrite` 和 UART。`fork` 增加文件引用，`exec` 保留描述符；echo 退出时 `fileclose` 减少引用，Shell 的引用仍有效。对应源码在 `xv6-riscv/kernel/proc.c`、`xv6-riscv/kernel/exec.c`、`xv6-riscv/kernel/vm.c`、`xv6-riscv/kernel/file.c`、`xv6-riscv/kernel/memlayout.h` 和 `xv6-riscv/kernel/riscv.h`。

## 图 3：时钟中断怎样返回原程序

[查看中断图](./03-时钟中断旅程.png)｜[编辑图源](./03-时钟中断旅程.puml)

1. 用户程序运行时收到 S 态时钟中断，`scause=0x8000000000000005`。硬件把被打断的 PC 写入 `sepc`，更新 `sstatus` 并按 `stvec` 跳到 `uservec`；此刻特权级已是 S 态，仍使用用户页表和用户 `sp`。

2. `uservec` 借 `sscratch` 暂存 `a0`，把通用寄存器写进当前进程的 trapframe，再切到该进程的内核页表、内核栈并调用 `usertrap`。`usertrap` 把 `stvec` 改成 `kernelvec`，保存 `sepc`，以便内核执行期间的新中断走内核入口。

3. `devintr` 识别时钟原因并调用 `clockintr`；CPU 0 持有 `tickslock` 更新 `ticks`、唤醒等时钟的进程，再设置下一次 `stimecmp`，最终向 `usertrap` 返回 2。`usertrap` 因此调用 `yield`：当前进程从 `RUNNING` 变成 `RUNNABLE`，持有 `p->lock` 经 `swtch` 把 CPU 交给调度器。

4. 调度器可先运行其他进程。原进程再次被选中后，从自己的内核栈继续执行 `usertrap` 的返回路径；`prepare_return` 设置下次用户陷入入口、`sepc` 和 `sstatus`，`userret` 切回用户页表并恢复寄存器，最后 `sret` 回到 U 态。时钟中断保留原 `sepc`，所以程序从被打断的位置继续；`ecall` 返回时才把 `sepc` 加 4。

对应源码为 `xv6-riscv/kernel/trap.c`、`xv6-riscv/kernel/trampoline.S`、`xv6-riscv/kernel/proc.c` 和 `xv6-riscv/kernel/swtch.S`。

## 目的与机理

### 实验目的

追踪一条命令从输入到程序退出的过程，并绘制运行流程、数据结构和时钟中断图。

### 具体机理

以下代码位置以仓库根目录中的 `xv6-riscv/` 为基准。

1. Shell 等待键盘输入，字符到达后，串口中断把字符送入缓冲区并唤醒 Shell。（代码：[user/sh.c:getcmd](../../xv6-riscv/user/sh.c)、[kernel/uart.c:uartintr](../../xv6-riscv/kernel/uart.c)、[kernel/console.c:consoleread、consoleintr](../../xv6-riscv/kernel/console.c)、[kernel/proc.c:sleep_prepare、wakeup](../../xv6-riscv/kernel/proc.c)）
2. Shell 读到完整命令后创建子进程，父进程进入等待，子进程装入要运行的程序。（代码：[user/sh.c:main、runcmd](../../xv6-riscv/user/sh.c)、[kernel/proc.c:kfork、kwait](../../xv6-riscv/kernel/proc.c)、[kernel/exec.c:kexec](../../xv6-riscv/kernel/exec.c)）
3. 子进程输出文字后退出，父进程回收子进程占用的资源。实验沿这个顺序绘制控制流图。（代码：[user/echo.c:main](../../xv6-riscv/user/echo.c)、[kernel/file.c:filewrite](../../xv6-riscv/kernel/file.c)、[kernel/console.c:consolewrite](../../xv6-riscv/kernel/console.c)、[kernel/uart.c:uartwrite](../../xv6-riscv/kernel/uart.c)、[kernel/proc.c:kexit、kwait](../../xv6-riscv/kernel/proc.c)）
4. 实验另取程序刚装入的时刻，绘制进程和内存状态，并单独绘制一次时钟中断的过程。（代码：[kernel/proc.h:proc](../../xv6-riscv/kernel/proc.h)、[kernel/exec.c:kexec](../../xv6-riscv/kernel/exec.c)、[kernel/vm.c:walk](../../xv6-riscv/kernel/vm.c)、[kernel/trap.c:usertrap、clockintr](../../xv6-riscv/kernel/trap.c)、[kernel/swtch.S:swtch](../../xv6-riscv/kernel/swtch.S)、[kernel/trampoline.S:uservec、userret](../../xv6-riscv/kernel/trampoline.S)）

## 现场检查点

对照三张图逐项指出下列证据：

1. 图 1 的箭头覆盖 `read → fork → exec → write → exit`，并继续画到 Shell 的 `wait` 回收；每次跨 U/S 态时指出用户栈、进程内核栈或调度器栈，以及 `cons.lock`、`p->lock` 的持有位置。
2. 图 2 的三个进程都列出 `state`、`parent`、`pagetable`、`sz`、`ofile`；从 echo 的 `pagetable` 连到三级页表，从 `ofile[1]` 连到 `struct file`、inode 和设备写函数。
3. 图 2 的 guard、用户栈、`TRAPFRAME`、`TRAMPOLINE` 都给出虚拟地址区间与 `PTE_U`、读写执行权限。
4. 图 3 从 `scause/sepc/sstatus`、trapframe 保存现场，经过 `yield/swtch`，到 `userret/sret` 恢复，标出 `tickslock` 和 `p->lock`。
5. 三处自主批注分别解释：输入睡眠怎样避免漏掉回车唤醒、`exec` 后哪些进程与文件字段仍沿用原值、时钟中断为何保持 `sepc` 而系统调用要加 4。
