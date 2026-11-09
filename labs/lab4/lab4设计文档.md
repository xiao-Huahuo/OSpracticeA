# Lab 4 设计文档：进程锁与两级优先级调度

本轮以 [V3 说明书](./lab4-实验说明书-学生版-V3.docx)和归档的 v2 增量包为依据，验收运行在单核 QEMU 上。学号给出的 `LAB4_POLICY_ID=9` 对应两级优先级与等待 8 tick 老化。`lab4-start` 保存了赠送接口接入、Lab 3 回归仍通过的起点；之后的调度与锁逻辑由个人内核实现。

本文记录 Lab 4 的调度设计。Lab 5 接入了 `kill` 与写时复制，并保留本轮单核调度，相关终止和内存交接见 [Lab 5 设计](../lab5/lab5设计文档.md)。

## 状态由谁维护

[进程状态图](./01-进程状态机.png)把 `UNUSED → USED → RUNNABLE → RUNNING`、休眠、退出与回收连到修改状态的函数和锁。[图源](./01-进程状态机.puml)可用于现场指认每条状态边。`struct proc` 持有用户页表、独立内核栈、trapframe、`context` 与一把 `p->lock`；`struct cpu` 持有当前进程指针、调度器 `context`、中断嵌套计数和同级轮转游标。单核启动时 `tp=0`，据此找到 CPU 0 的结构。

`p->lock` 保护进程状态、睡眠通道、调度统计与策略字段。`wait_lock` 保护 `parent` 关系和僵尸认领，取锁顺序是 `wait_lock → p->lock`；输入缓冲和全局 tick 各有条件锁，休眠与唤醒遵循 `input_lock/tickslock → p->lock`。分配 PID 的锁独立使用。自旋锁通过原子交换维护互斥，`noff/intena` 使嵌套取锁后只在最外层恢复原中断状态。

创建时 `allocproc` 在槽锁下把 `UNUSED` 改为 `USED`，释放锁后分配页表和栈；失败清理与父进程回收都先保留 `USED`，待资源归还后再发布 `UNUSED`。`fork` 在 `wait_lock` 和子锁下发布亲子关系及 `RUNNABLE`。`exit` 先在 `wait_lock` 下通知父进程，再只持自身锁设为 `ZOMBIE` 并切走；`wait` 认领僵尸后释放锁，在进程上下文回收页面。回收期间该槽仍是 `USED`，新的 `fork` 无法抢走它。

## 两种现场与三个栈

赠送的 `swtch.S` 只搬运内核 `context` 的 `ra`、`sp`、`s0`～`s11`，共 14 个被调用者保存寄存器。`a0/a1` 指向旧、新 `context`；恢复新 `ra` 后的 `ret` 就是切换后的继续位置，无需另存一个 PC。调用者保存寄存器由编译器按普通函数调用约定处理；用户全部通用寄存器另由 `trampoline.S` 保存在 trapframe。新进程的 `context.ra=forkret`、`context.sp=内核栈顶`，首次调度由 `forkret` 释放调度器交来的进程锁。

从 A 的用户态切到 B 时，用户陷入先在 A 的用户页表下进入跳板，随后用 A 的内核页表和内核栈；`sched` 经 `swtch` 转到 CPU 的调度器栈。调度器持 B 的进程锁调用 `swtch`，恢复 B 的内核栈和上次停在内核中的位置；`userret/sret` 最后切回 B 的用户页表与用户栈。调度器拥有独立栈，因此父进程回收 A 的内核栈后，调度器仍能继续运行。

`sched` 在切换前逐项检查：当前进程锁已持有、`noff==1`、状态已离开 `RUNNING`、中断关闭。`yield` 获取本进程锁并设回 `RUNNABLE`；`sleep` 在锁下设 `SLEEPING`；`exit` 设 `ZOMBIE`。锁跨越 `swtch`：调度器返回后释放让出者的锁，进程从 `sched` 返回后释放自己的锁；首次调度由 `forkret` 释放。

## 休眠唤醒与丢失通知

控制台读取先持 `input_lock` 检查缓冲，空时调用 `proc_sleep(input, &input_lock)`。它先取得本进程锁，再释放输入锁、登记通道并设为 `SLEEPING`，然后切换。UART 收到字符时持输入锁写入并调用 `proc_wakeup`；唤醒者持目标进程锁改为 `RUNNABLE`。`pause(n)` 使用相同协议，以 `tickslock` 保护全局 tick，时钟中断在锁下递增并唤醒等待者。`wait/exit` 使用 `wait_lock` 与进程锁完成同样的条件交接。

若 A 检查输入为空后先放 `input_lock`，尚未取得 `p->lock`；B 此时写入字符并调用 `wakeup`，只看见 A 仍在运行，通知便落空。A 随后设为 `SLEEPING`，没有后续输入就一直等。为验证这个窗口，我只在临时内核副本中把 `sleep` 改成先放条件锁并强制 `yield`：课程 `bench` 五秒内停在第一轮，未输出首项结果。正式源码保持先拿 `p->lock` 的顺序，`bench` 的 100 轮往返和 8 子进程回收通过。

## 时钟抢占与 ID 9 选择

`LAB2_TICK=1` 在当前实现中是时钟中断周期的倍数，`stimecmp` 每次推进一个约 0.1 秒的 tick。时钟中断更新 `ticks`、唤醒 `pause` 并给处于 `RUNNABLE` 的低档进程累计等待时间；从用户态进入的时钟分支另给当前进程的 `cpu_ticks` 与 `last_slice_ticks` 各加 1，再调用 `yield`。内核态时钟中断仍恢复原 `sepc/sstatus` 返回，单核基础验收只在用户态抢占。

所有进程默认处于高档。`setickets(1)` 把当前进程设为低档，`setickets(n>1)` 设为高档，数值本身也保留在 `tickets`；子进程继承父亲的基础档和票数。调度器从上次选中槽的下一位扫描，优先取高档，同档轮转。低档连续处于 `RUNNABLE` 达 8 tick 后临时提升到高档，获得一次 CPU 后恢复基础低档，下一轮等待重新计时。这样纯计算的高档进程先运行，低档也能定期获得 CPU。彩票和步长测试只适用于其他学号策略，本学号以两段 `priority9` 观测用例证明前后变化。

## 系统调用与课程测试

| 接口 | 本轮行为与边界 |
| --- | --- |
| `pause(n)` | `n<0` 返回 `-1`，`n=0` 立即返回，正数用 `tickslock` 与 `sleep` 等待足额 tick。 |
| `schedstat(pid, &cpu, &slice)` | `pid=-1` 查自身；在目标进程锁下取得两个整数快照，放锁后通过 `copyout` 写回已验证的用户地址；无效 PID、已退出进程或非法地址返回 `-1`。 |
| `time_rdtime()` | 直接返回 `time` CSR 的硬件计数，供课程测试计算截止时刻。 |
| `setickets(n)` | `n<1` 返回 `-1`；正数保存设置，并按上述 ID 9 约定选择基础优先级。 |

增量包的 `swtch.S`、系统调用号、用户声明和桩，以及 `bench/lottery_test/stride_test` 均按包内字节接入。赠送测试辅助文件 `common.c` 与现有 Shell 退格钩子同名，因此原字节保存为 `user/lab4_common.c`，仅链接到三个课程测试和个人 `priority9`。`kill` 与双核属于本轮可选项；基本验收使用单核，课程 v2 测试在截止时刻自行退出，无需 `kill`。

## 运行证据

干净构建后，`test_lab4.py` 核对 `PASS: bench`、`RESULT concurrent_children = 8`、两段优先级观测和页表重放，连续三轮均通过。一次现场观测中，前 4 tick 的高低 CPU 统计为 `4:0`，老化后的累计值为 `17:2`。Lab 3 的页表、guard、跨页拷贝、两轮 OOM 回收与后台并发通过；Lab 2 交互、Lab 1 串口、课程 UART 脚本以及 Lab 3 条件编译失败自测均通过。课程 `swtch.S` 自带行尾空格，保留原字节，自写文件另做差异检查。
