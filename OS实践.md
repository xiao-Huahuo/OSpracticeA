> 荒野求生手搓超级玛丽: 二进制编码->门->数电元件->计组元件(时钟,寄存器,CPU,A,LU加法器,乘法器)->物理内存,磁盘->执行可执行程序的能力->汇编->C->OS内核通过C的可执行程序启动->特权级->Shell执行用户程序->系统调用和中断异常->虚拟内存->进程调度->文件系统.

# 概括
**lab1**本质就是先通过引导程序引导CPU入内核,然后建立C环境,配置,然后mret,也就是从M态变成S态,这样就正式完成了硬件级别的配置,进入S态内核.
主要代码文件: (==`kernel/kernel.ld`、`kernel/entry.S`、`kernel/start.c`、`kernel/main.c`、`kernel/console.c`、`kernel/printf.c`==)

**lab2**分两块,一块是系统调用和中断异常,一块是Shell运行整个程序.
- 系统调用和中断异常 : 先(通过ecall(属于系统调用))将U态的CPU陷入到S态,然后用trampoline保存用户现场到trapframe,usertrap分析原因,如果是系统调用就执行之前用户寄存的系统调用号对应的调用,如果是中断或异常就需要其他处理,前者需要pc+4,因为ecall的长度是4,后者无需. 最后恢复trapframe,通过sret回到U态.
- Shell运行程序 : 实际上就是Shell接受一个指令,然后Shell fork一个子进程,自己wait,子进程exec成用户需要的指令,执行完之后就exit,Shell恢复原样.
主要代码文件: (==`kernel/trap.c`、`kernel/trampoline.S`、`kernel/kernelvec.S`、`kernel/syscall.c`、`kernel/proc.c`、`kernel/proc.h`、`kernel/console.c`、`user/sh.c`==)

**lab3**比较离散,就是建立一个Sv39三级页表,在内核和物理内存之间建立虚存,CPU通过VPN找PPN进而找到物理地址,在这个过程中使用TLB缓存PPN,没缓存的就访存去三级页表里面找. 页表的子结构为PTE,其包含PPN或物理页号,以及标志位(其中COW标志位在Lab5中重点使用).在这个地方建立起内核页表和用户页表的区别(在Lab4中重点使用)
主要代码文件: (==`kernel/vm.c`、`kernel/vmcore.h`、`kernel/kalloc.c`、`kernel/riscv.h`、`kernel/proc.c`、`kernel/trampoline.S`==)

**Lab4**则是建立进程调度系统,采用优先级调度+RR+8tick老化进行进程的调度.
- 进程的切换 : 由于进程包含用户栈和内核栈,因此进程的切换可以"被视为中断",需要内核陷入S态,即利用Lab2的中断流程,保存Trapframe(用户程序的现场)+Context(内核的现场),随机usertrap发现原因为调度中断,于是送给调度器调度(具有独立的调度器栈),调度完成后倒序恢复新进程现场(先内核再用户),然后sret回到U态.
- 丢失唤醒 : 进程调度是涵盖Shell的,但是这会带来一个问题,即如果Shell准备被休眠的过程中用户触发了中断,此时Shell还没有SLEEPING,因此无法唤醒,Shell进入休眠. 解决方式是准备两个自旋锁: 条件锁和进程锁,必须先获取进程锁再释放条件锁,Shell持有条件锁时UART禁止修改缓冲区,Shell持有进程锁时UART禁止修改Shell的状态.
主要代码文件: (==`kernel/proc.c`、`kernel/proc.h`、`kernel/swtch.S`、`kernel/trap.c`、`kernel/spinlock.c`、`kernel/console.c`==)

**Lab5**分为两块,一个是COW写时复制fork优化,一个是exec参数传递优化.
- fork优化 : 子进程和父进程一开始两个页表共享物理页,此时子进程需要进行写,MMU检查PTE发现W=0,于是触发Lab2的异常机制,内核陷入S态,保存现场,分析原因,发现是**写缺页异常**,交给cow_alloc,cow_alloc发现COW=1,即物理页为写时复制页,就根据引用计数情况来划分 : 如果是1,就设置W=1;如果>1,复制一个新物理页且W=1,并将子进程PTE指向它.解除COW标记,刷新TLB中旧缓存,然后就是恢复现场,sret回到U态.
- exec优化: 之前的exec传递不了参数,因为子进程fork之后参数所在的内存被exec带来的程序内存覆盖掉了.解决方法是把参数copyin到内核缓冲区,exec加载用户栈,然后再从内核缓冲区中copyout出来.
主要代码文件: (==`kernel/vm.c`、`kernel/vmcore.h`、`kernel/kalloc.c`、`kernel/proc.c`、`kernel/trap.c`、`kernel/syscall.c`==)

**Lab6**本质上就是在内核和磁盘之间建立文件系统,将4KB物理页换成了1KB磁盘块,将位图换成了磁盘位图,使用 LFU+同频最早装入 的Cache替换算法建立Cache缓存机制,最终建立起`open → FD → inode → bmap → Cache → 磁盘块`的文件查找链.并且实现了WAL,写入顺序为 写日志数据->写日志头(提交)->写回原位->清空日志头,提交前断电就清空,提交后断电就保持. 另外还实现了exec加载磁盘中程序的流程,即通过目录项找ELF文件的inode然后读取磁盘中的可执行文件,然后加载程序到内存. 
主要代码文件: (==`kernel/fs.c`、`kernel/fs.h`、`kernel/file.c`、`kernel/file.h`、`kernel/sysfile.c`、`kernel/bio.c`、`kernel/buf.h`、`kernel/sleeplock.c`、`kernel/log.c`、`kernel/virtio_disk.c`、`kernel/proc.c`、`kernel/elf.h`、`mkfs/mkfs.c`==)
# Lab1
### 目标
配置并启动内核.
### 流程
1. QEMU启动虚拟计算机,提供虚拟的"硬件环境".
2. CPU从`0x1000`开始上电取指令.
3. CPU通过QEMU提供的一小段引导程序(Boot ROM),来到内核入口`_entry`(位于`0x80000000`).(==`kernel/kernel.ld`==)
4. 初始化C语言运行环境: 清零BSS,准备内核栈. 然后就可以开始调用C语言编写的`kernel/start.c`. (==`kernel/entry.S`,`kernel/course_sid.h`==)
	- **BSS**: 未初始化或零初始化的全局数据.
	- **内核栈**: 在BSS中预留4KB(个人参数要求),将CPU的SP(栈指针)设置为顶部,作为栈顶,栈就向低地址增长:$$4\times (1+2024302111239\mod3)=4KB$$
5. 完成CPU必要配置(PMP,异常委托,关闭分页),防止CPU连自己的指令都没有权限读取. 完成后执行`mret`,降低CPU特权级$M\to S$. (==`kernel/start.c`,`kernel/riscv.h`==)
	**PMP(物理内存保护)**: 允许 S 态读取、写入和执行**必要的物理内存**，也允许访问 UART 等设备.
	**异常委托**: 允许 S 态处理部分**异常和中断**.
	**关闭分页**: 设置`satp = 0`.
6. 运行内核. (==`kernel/main.c`==)
	内核主函数`kernel_main`打印学号和自检,表示内核开始运行.
7. 用 UART (串口) 使用轮询算法查询`0x10000000`并输出字符 (==`kernel/printf.c`,`kernel/console.c`,`kernel/memlayout.h`==)
	**串口节流**: 每次发送23个字节(个人参数要求),执行一次节流(执行32个`nop`空操作指令):$$16+(2024302111239\mod 16)=23$$
	**Banner行协议**: 个人参数要求是协议0,直接使用`kprintf`输出明文,结尾用`\n`换行.
### 知识
##### 地址空间
地址空间自低向高：代码段（.text）→ 数据段（.data / .bss）→ 栈保护页（Guard Page）→ 用户栈（User Stack）→ 向上增长的堆（Heap）→ 空洞 → 高位保留页陷阱帧页（TRAPFRAME）→ 跳板页（TRAMPOLINE）
![[static/Pasted image 20261206190610.png]]
##### 三个特权级
特权级: CPU自身的三种运行状态.
普通程序只能在 U 态运行，操作系统内核拥有更高的 S 态权限，而 M 态主要负责最底层的硬件配置.
M(机器态): 硬件级权限和底层配置
S(监管态): 内核级权限
U(用户态): 用户程序级权限
### 问题
##### 问题1: 为什么内核必须放在0x80000000
> `kernel/kernel.ld`、`kernel/entry.S`

因为QEMU提供的RAM内存的起始地址就是`0x80000000`,访问其他地方没有用,甚至会导致错误.
![[static/Pasted image 20261202103412.png]]

##### 问题2: 代码中实现个人行协议的函数,阐明转义逻辑
> `kernel/course_sid.h`、`kernel/main.c`、`kernel/printf.c`、`kernel/console.c`

原说明书规定了三种 **Banner 行协议**：

|协议|输出方式|
|---|---|
|0|原始明文 + 换行|
|1|每个字节后追加一个 `.`|
|2|输出完成后追加校验和|

本项目的个人协议为 0，因此直接使用 `kprintf` 输出明文，末尾使用 `\n` 换行.

##### 问题3: 内核栈分配在哪里？SP 初值必须与哪个文件的配置保持一致？删除 PMP 配置会发生什么异常？
1. 内核栈分配在BSS段,大小为$$4\times (1+2024302111239\mod3)=4KB$$
2. SP初值: `kernel/entry.S` 根据 `kernel/course_sid.h` 中的 `LAB1_STACK_KB` 预留栈空间，并将 SP 设置为经过 16 字节对齐的 `stack0_top`.
3. 删除PMP: CPU可能没有必要的权限访问自己的指令,会产生**Instruction Access Fault（指令访问异常，cause=1）**,导致终端无输出.

# Lab2
### 目标
局限: lab1内核启动后只能用UART打印字符,且只能运行自己写的代码,不能运行其他程序,不能接收用户收入.
目标: 启动Shell,接收用户指令,运行程序.
### 流程

Shell接收用户指令并运行`hi`的流程:
1. Shell接收指令`hi`. (==`user/sh.c`,`user/common.c`,`kernel/console.c`==)
2. Shell触发系统调用`fork`,创建子进程. (==`user/sh.c`,`kernel/syscall.c`,`kernel/proc.c`==)
3. 子进程:
	1. 触发系统调用`exec`,将原来的程序替换成`hi`. (==`kernel/syscall.c`,`kernel/proc.c`==)
	2. 执行`hi`程序. (==`user/hi.c`==)
	3. 触发系统调用`exit`,退出. (==`kernel/syscall.c`,`kernel/proc.c`==)
4. 原来的Shell:
	触发系统调用`wait`,等待子进程退出. (==`user/sh.c`,`kernel/syscall.c`,`kernel/proc.c`==)
5. Shell继续等待下一条指令. (==`user/sh.c`==)
![[static/Pasted image 20261206165416.png]]
### 知识
##### 系统调用
局限: Shell处于U态,不能控制内核.
**基本思想**: 让CPU暂时进入S态("陷入"),操作内核,完成后再返回U态的Shell.
**流程**: ==🔴陷入$\to$保存$\to$分析原因$\to$PC+4$\to$分发系统调用$\to$恢复$\to$返回==
1. 用户程序通过**CPU的通用寄存器**将**系统调用号和参数**传递给内核.(==`user/usys.pl`、`kernel/syscall.h`==)
2. 用户程序调用`ecall`,使CPU从U态陷入S态. (==`kernel/riscv.h`、`kernel/trap.c`、`kernel/trampoline.S`==)
	执行 `ecall` 后，CPU 硬件自动保存：
	1. `sepc`:当前指令地址.
	2. `scause`:陷入原因
	3. `sstatus`:原来的权限和中断状态。
3. 保存用户程序现场到 Trapframe , Trampoline切换到内核栈和内核页表,进入`usertrap`函数. (==`kernel/trampoline.S` 中的 `uservec`、`kernel/proc.h` 中的 `trapframe`==)
	**Trapframe**保存的内容:
	- 用户程序运行现场: 31个通用寄存器,用户程序执行位置.
	- 内核信息: 内核栈指针(SP),内核页表,内核处理函数地址.
	**Trampoline**: 负责在用户态和内核态之间转换的程序.
4. `usertrap`分析陷入原因(`scause`)并执行不同的操作.(==`kernel/syscall.c`、`kernel/syscall.h`==)
	- 系统调用: `syscall`
	- 中断
	- 异常
5. (**仅系统调用需要,中断和异常不需要**)`sepc+4`,以防内核切换到用户程序后又回到原处,陷入无限循环.(==`kernel/trap.c`==)
6. **系统调用分发**: 找到第1步用户程序寄存的系统调用号和参数,调用相应的系统调用程序.(==`kernel/syscall.c`==)
7. **恢复现场**: 写入返回值, 恢复Trapframe中保存的寄存器和用户栈,然后执行`sret`,使CPU从S态回到U态.(==`kernel/trap.c`、`kernel/trampoline.S`==)

**常见的系统调用**:

| 名称      | 作用                         | 用法                 | 主要代码位置                       |
| ------- | -------------------------- | ------------------ | ---------------------------- |
| `read`  | 从设备或文件读取数据到用户缓冲区           | `read(0, buf, n)`  | `kernel/sysfile.c:sys_read`  |
| `fork`  | 创建子进程，父进程返回子进程 PID，子进程返回 0 | `pid = fork()`     | `kernel/proc.c:proc_fork`    |
| `exec`  | 替换当前进程的程序及用户地址空间           | `exec("hi", argv)` | `kernel/proc.c:proc_exec`    |
| `sbrk`  | 调整堆空间大小，返回原堆顶地址            | `sbrk(4096)`       | `kernel/proc.c:proc_sbrk`    |
| `write` | 将用户缓冲区的数据写入设备或文件           | `write(1, buf, n)` | `kernel/sysfile.c:sys_write` |
| `exit`  | 终止当前进程，进入 ZOMBIE 状态        | `exit(0)`          | `kernel/proc.c:proc_exit`    |
| `wait`  | 等待子进程退出并回收资源               | `wait(&status)`    | `kernel/proc.c:proc_wait`    |
**常见的内核函数**:

| 名称 | 作用 | 用法 | 主要代码位置 |
| -- | -- | -- | ------ |
| `copyin` | 安全地将数据从用户空间复制到内核空间 | `copyin(pt, dst, srcva, len)` | `kernel/vm.c` |
| `copyout` | 安全地将数据从内核空间复制到用户空间,必要时处理COW | `copyout(pt, dstva, src, len)` | `kernel/vm.c` |
| `copyinstr` | 安全读取用户空间中的字符串,直到`\0` | `copyinstr(pt, dst, srcva, max)` | `kernel/vm.c` |
| `kalloc` | 分配一个4KB物理页,引用计数置1 | `pa = kalloc()` | `kernel/kalloc.c` |
| `kfree` | 物理页引用计数减1,归零时释放 | `kfree(pa)` | `kernel/kalloc.c` |
| `walk` | 沿三级页表查找PTE,必要时创建中间页表 | `walk(pt, va, alloc)` | `kernel/vm.c` |
| `vmmap` | 建立虚拟地址与物理地址之间的映射 | 指定页表、虚拟地址、物理地址、长度及权限 | `kernel/vm.c` |
| `cow_alloc` | 处理COW页,复制物理页或恢复写权限 | 指定目标页表及故障地址 | `kernel/vm.c` |
| `swtch` | 保存旧Context,恢复新Context | `swtch(&old, &new)` | `kernel/swtch.S` |
| `proc_sleep` | 使当前进程休眠,让出CPU | 指定等待通道及条件锁 | `kernel/proc.c` |
| `proc_wakeup` | 将等待指定事件的休眠进程置为RUNNABLE | `proc_wakeup(chan)` | `kernel/proc.c` |
##### 中断

局限: Lab1用UART轮询输出字符浪费了大量的资源.
**基本思想**: 平时正常执行程序,中断时CPU处理键盘输入.
**流程**:
1. 用户键盘输入字符.
2. UART收到字符,产生中断请求. (==`kernel/console.c`==)
3. PLIC(平台级中断控制器)将中断送给CPU. (==`kernel/trap.c`,`kernel/memlayout.h`==)
4. CPU暂停原来的程序,自己进入S态(相当于用户触发`ecall`),进而进入上面的系统调用流程. (==`kernel/trap.c`,`kernel/console.c`,`kernel/trampoline.S`,`kernel/kernelvec.S`==)

中断与系统调用的区别: 区别在于,系统调用是用户程序主动执行 `ecall` 引起的，而硬件中断不需要用户程序执行任何特殊指令.

##### 环形缓冲区
**环形缓冲区**: **循环队列**,UART放入字符,Shell取走字符.(==`kernel/console.c`==)
本项目中缓冲区容量为128Byte(个性化参数):$$32\times(1+2024302111239\mod4)=128 Byte$$
缓冲区语义为1(个性化参数),即每收到一个字符就尝试唤醒并读取进程.


### 问题
##### 问题1: `ecall`和`sret`的硬件行为是什么?为什么需要`spec+4`?
> `kernel/trap.c`、`kernel/trampoline.S`、`kernel/riscv.h`

`ecall`: CPU从U陷入S,并保存`sepc`(当前指令地址),`scause`(陷入原因),`sstatus`(原CPU状态)
`sret`: CPU从S返回U,从`sepc`地址继续执行用户程序.
`spec+4`的原因: `ecall`指令是4Byte,回到原地址会再次执行`ecall`导致无限循环.

##### 问题2: 指出个人缓冲区容量宏，解释缓冲语义的唤醒逻辑。如果容量改为 8 字节，会发生什么？
> `kernel/course_sid.h`、`kernel/console.c`

项目中缓冲区容量为128Byte,缓冲区语义为1(每收到一个字符就尝试唤醒等待进程).

改成8Byte: 太小了,新输入字符被丢弃.

##### 问题3: 指出中断向量切换和系统调用分发的具体行号
> `kernel/trap.c`、`kernel/syscall.c`

**中断向量切换**：修改 `stvec` 寄存器，决定 CPU 发生陷入后从哪里开始执行。

|位置|作用|
|---|---|
|`trap.c:63`|初始化为 `kernelvec`|
|`trap.c:97`|进入内核后切换为 `kernelvec`|
|`trap.c:165`|返回用户态前切换为 `uservec`|

**为什么要切换**：用户态陷入需要将用户现场保存到 Trapframe，而内核态陷入只需要将当前现场保存到内核栈，两者的处理流程不同。

**系统调用分发**：

|位置|作用|
|---|---|
|`syscall.c:150`|使用 `switch` 根据 `a7` 中的系统调用号选择处理函数|
|`syscall.c:177`|将返回值写入 Trapframe 中的 `a0`|

# Lab3
### 目标
建立虚拟内存.
### 流程
完整的CPU访问虚拟内存流程:
1. CPU发出虚拟地址VPN,要求获取页的物理地址PPN.
2. MMU查询TLB:
	- TLB命中: 直接将PPN转交给CPU.
	- TLB未命中: 需要访存,访问Sv39页表,并修改TLB.
3. CPU得到了物理地址PPN,进而可以访问真实的物理块.
![[static/Pasted image 20261203170819.png]]
### 知识
##### 物理内存分配
QEMU提供128MB的RAM,将物理内存划分为4KB的物理页.总物理页数:$$\frac{128\times1024\times1024}{4096}=32768页$$
**物理页分配器(指令`kalloc`)**: 找到可以使用的物理页的硬件.(==`kernel/kalloc.c` 中的 `kalloc`，`kernel/vm.c` 中的 `walk`==)
采用**位图**(==`kernel/kalloc.c`==)来记录物理页分配的情况,即使用01数组来记录占用与空闲状态(0为占用,1为空闲),每次找地址最低的空闲页(升序分配,个性化参数):$$2024302111239\mod3=0$$
![[static/Pasted image 20261203111043.png]]
位图大小:$$32768\div8=4096Byte=4KB$$
##### 虚拟内存
**MMU(内存管理单元)**: CPU 中负责根据页表进行地址转换、检查访问权限的硬件.
**页表**：记录虚拟地址与物理地址之间的映射关系的数据结构. (==`kernel/vm.c`、`kernel/riscv.h`==)
**Sv39三级页表**: 39位,其中三级9位虚拟地址VPN,页内偏移12位.(==`kernel/riscv.h`、`kernel/vm.c`==)
![[static/OIP-C.webp]]
利用虚拟地址中的三个索引，逐层找到下一张表，直到找到最终的物理页号PPN，再加上页内偏移,得到最终的物理地址.(==`kernel/vm.c` 中的 `walk`、`vmaddr`，`kernel/riscv.h`==)![[static/Pasted image 20261203113449.png]]
**PTE**: 本项目采用普通的4KB页映射,因此在第三级页表L0中找到物理页.![[static/Pasted image 20261203115418.png]]
**TLB(快表)**: 缓存最近查询的VPN到物理地址的转换结果,未命中时使用MMU访存.(==`kernel/vm.c`、`kernel/riscv.h`==)

与页表相关的内核函数:
(==`kernel/vm.c` 中的 `walk`、`vmaddr`==)

| 函数      | 职责                             |
| ------- | ------------------------------ |
| `walk`  | 沿三级页表查找目标 PTE 的地址，必要时创建缺失的中间页表 |
| `vmmap` | 调用 `walk` 找到 PTE，进而读取或修改 PTE   |
内核使用 `copyin`、`copyout` 安全访问用户地址空间.
##### 内核页表与用户页表
> ==`kernel/vm.c`、`kernel/proc.c`、`kernel/course_sid.h`、`kernel/riscv.h`、`kernel/trampoline.S`、`kernel/trap.c`==

**内核页表**: 采用恒等映射，即虚拟地址等于物理地址.
**用户页表**: 为每个进程建立独立的虚拟地址空间，使不同进程的内存相互隔离.
	用户栈下方设置两个**保护页**（个性化参数）:$$1+(2024302111239\mod2)=2$$不允许访问，防止栈越界破坏其他数据.
![[static/Pasted image 20261203130500.png]]
`satp`寄存器: 保存了分页模式MODE,地址空间标识ASID,以及当前根页表的物理页号PPN.(==`riscv.h:258~260`、`vm.c:555`==)
- 内核通过修改 `satp`，决定 CPU 接下来使用哪一个地址空间.
- CPU 通过 `satp` 寄存器选择当前使用的页表，通过 Trampoline 在两张页表之间安全切换.

### 知识
##### 问题1：Sv39 分页模式下，发生一次 TLB 未命中的地址翻译需要访问几次物理内存？依靠什么硬件机制降低开销？
> ==`kernel/vm.c`、`kernel/riscv.h`==
- **访存**：查询三级页表，需要访问物理内存 3 次, 得到物理地址PFN后，再访问目标数据 1 次，共 4 次。
- **优化机制**：**TLB**（快表）缓存完整的地址映射，**页表遍历缓存**（Page Walk Cache）缓存中间级页表的查询结果。

##### 问题2：拆除虚拟地址映射时，为什么必须先将 PTE 置为无效，再释放物理页？颠倒顺序会发生什么？
> ==`kernel/vm.c`、`kernel/kalloc.c`==

**正确顺序**：**清除 PTE → 刷新 TLB → 释放物理页**.
如果先释放物理页，该物理页可能被重新分配给进程 B，而进程 A 的页表或 TLB 仍然保留旧映射，导致 A 能够非法访问甚至修改 B 的数据，破坏内存隔离。

##### 问题3：copyin 与 memcpy 的本质区别是什么？直接使用 memcpy 处理用户指针会导致什么攻击？
> ==`kernel/vm.c`、`kernel/syscall.c`==

**copyin**：查询用户页表，检查地址及访问权限，将用户虚拟地址转换为物理地址，再逐页复制数据。
**memcpy**：直接在当前地址空间复制数据，不检查用户地址是否合法，也不会查询用户页表。
如果直接使用 `memcpy`，恶意用户可以传入内核地址，诱导内核读取敏感数据，造成**内核信息泄露**；传入非法地址还可能导致内核崩溃。

# Lab4
### 目标
建立进程调度和进程同步机制,允许多个进程共享CPU.
### 知识
##### 进程状态的状态图
![[static/Pasted image 20261204085946.png]]

##### 进程调度

###### 调度算法
项目策略(个性化参数):$$2024302111239\mod10=9$$即调度算法为**优先级调度+同级RR+老化**.(==`kernel/proc.c`、`kernel/course_sid.h`==)
	1. 高优先级进程优先进行.(非抢占式)
	2. 同级进程采用RR(时间片轮转).
	3. 老化: 低优先级进程连续处于就绪状态达到 8 个 tick，临时提升至高优先级(非抢占式)，获得一次运行机会后恢复低优先级.(防止有些进程始终运行不了,称为"进程饥饿")
###### 用户栈/内核栈/调度器栈
为什么一个程序同时有用户栈和内核栈? 因为**一个进程不仅需要执行自己的用户代码，还可能需要进入内核执行系统调用等内核代码**，而这两种代码的运行环境必须相互隔离.
- 用户栈/内核栈 是根据**用户进程数量**决定的,而用户页表/内核页表则是根据**各自数量**决定的.例如,有三个用户进程,1个内核,则有3个用户栈,3个内核栈,3个用户页表,1个内核页表.
- 调度器栈是独立于任何进程的内核栈的,因为用户程序可能彻底退出,退出时内核栈会清空,导致调度器状态被重置.(==`kernel/proc.h:cpu`==)
Trapframe(==`kernel/proc.h:trapframe`==)保存用户程序的寄存器现场,而Context(==`kernel/proc.h:context`==)则保存内核的执行现场,转而运行调度器.(==`swtch.S`==)

![[static/Pasted image 20261204091940.png]]
`swtch`函数: 切换内核上下文.(`swtch.S`)
	保存的内容:
	- `s0`～`s11`：12 个被调用者保存寄存器。
	- `sp`：栈指针，用于恢复原来的栈。
	- `ra`：返回地址，用于恢复原来的执行位置。

###### 进程切换
进程控制块PCB: 进程的基本信息单元.(==`kernel/proc.h:struct proc`==)
设有用户进程A和B,切换进程(==`kernel/proc.c`,`kernel/trap.c`,`kernel/trampoline.S`,`kernel/swtch.S`==)的流程:
1. 进程A在运行(U)
2. 时钟中断,CPU介入(S).
3. Trampoline保存A的用户现场,保存A的内核现场,A让出CPU.(S)
4. 调度器根据调度算法,选择B.(S)
5. 恢复进程B的内核现场(S),恢复B的用户现场(U).
经过的栈: 
	A 用户栈 → A 内核栈 → CPU 调度器栈 → B 内核栈 → B 用户栈
![[static/Pasted image 20261206163412.png]]
切换过程中页表的变化:![[static/Pasted image 20261206193343.png]]
##### 自旋锁
**互斥锁(Mutex)**: 尝试获取锁,获取失败时进入休眠(阻塞),锁释放时被唤醒,重新参与锁竞争获取锁.
**自旋锁(Spinlock)**: 尝试获取锁,获取失败时循环检查(占用CPU),直到获取成功.(==`kernel/spinlock.h`,`kernel/spinlock.c`==)
- 每个进程拥有一把自旋锁.
- 内核获取自旋锁之前**必须关闭中断**.否则会导致中断程序和内核竞争自旋锁,导致**死锁**.释放最外层的锁时再恢复原来的中断状态.
- 进程A的进程锁只能被进程B切换,以防A的CPU还未离开A的内核栈而B的CPU也来使用A的内核栈.
##### 休眠与唤醒
**丢失唤醒**: 
	假设有一个Shell进程和一个用户进程A.理论上,当Shell缓冲区没有输入时,调度器自动安排进程A进程. 当输入来临,UART收到字符,就会唤醒SLEEPING的Shell.
	但是此时出现了一个同步问题: 恰好在**Shell检查缓冲区发现没有字符,准备休眠的过程中**,UART收到了字符,尝试唤醒Shell.("Shell准备睡觉,而UART闹钟响了")
	由于**UART只能唤醒SLEEPING**的Shell,而Shell还没有进入SLEEPING,所以**Shell唤醒失败**.
解决方案: (==`kernel/proc.c:proc_sleep`,`kernel/proc.c:proc_wakeup`==)
	准备两个自旋锁:
	- 条件锁: 保护唤醒缓冲区,保护有没有字符这个条件
	- 进程锁: 保护Shell休眠
	Shell 检查缓冲区时，需要持有条件锁，进入休眠时，需要持有进程锁. 
	**持有顺序**: **先持有条件锁,获取进程锁之后,才能释放条件锁.**
![[static/Pasted image 20261206234516.png]]
![[static/Pasted image 20261206234457.png]]
### 问题
##### 问题1：`swtch` 只保存 14 个寄存器，没有单独保存 PC，为什么能够切换回来？
> `kernel/swtch.S`、`kernel/proc.h`

保存 `s0~s11`、`sp`、`ra` 共 14 个寄存器，其余寄存器由函数调用约定处理。恢复 `sp` 可以恢复原来的栈，恢复 `ra` 后执行 `ret` 即可返回原来的执行位置。用户态现场另由 Trapframe 保存。

##### 问题2：从进程 A 的用户态切换到进程 B 的用户态，依次经过哪些栈？
> `kernel/trampoline.S`、`kernel/proc.c`、`kernel/swtch.S`

A 用户栈 → A 内核栈 → CPU 调度器栈 → B 内核栈 → B 用户栈。

调度器使用独立的栈，避免进程退出后回收内核栈时影响调度器运行。

##### 问题3：为什么休眠时必须先获取进程锁，再释放条件锁？
> `kernel/proc.c`、`kernel/console.c`、`kernel/spinlock.c`

如果先释放条件锁，唤醒方可能在进程登记休眠之前完成唤醒，导致进程错过通知。

先获取进程锁，再释放条件锁，可以保证唤醒方必须等到休眠登记完成后才能修改进程状态，防止**丢失唤醒**。

# Lab5
### 目标
原本: 每次`fork`一个Shell, 就要复制父进程所有的用户内存,`exec hi`又会丢弃掉这个内存,加载`hi`程序的用户内存,纯浪费.
目标: 实现**COW(Copy-on-Write,写时复制)**.

### 流程
> ==`kernel/trap.c:usertrap`、`kernel/vm.c:cow_alloc`、`kernel/kalloc.c`==

在`fork`中加入COW机制后,当子进程B需要将共享物理页中的`x=10`改为`x=20`时:
1. 初始: A和B共享物理页X.(==`kernel/proc.c:proc_fork`、`kernel/vm.c:vmclone`==)
   - A: W=0,COW=1.
   - B: W=0,COW=1.
   - X: `x=10`,引用计数=2.
2. B尝试将`x=20`写入共享页X,MMU检查PTE,发现B的W=0.(==MMU硬件、`kernel/riscv.h`、`kernel/vmcore.h`==)
3. CPU触发**写缺页异常(Store Page Fault,cause=15)**.(==CPU硬件、`kernel/trap.c:usertrap`==)
4. CPU陷入S态,Trampoline保存现场,切换内核栈和内核页表,`usertrap`分析原因发现是写缺页异常,`cow_alloc`检查发现X是写时复制页.(==`kernel/trampoline.S:uservec`、`kernel/trap.c:usertrap`、`kernel/vm.c:cow_alloc`==)
5. 对于共享物理页X:
	- 如果引用计数大于1,则分配并复制出新的物理页Y,将B的PTE指向Y并设置W=1.
	- 如果引用计数=1,则直接设置W=1,恢复写权限.
	(==`kernel/vm.c:cow_alloc`、`kernel/kalloc.c:kref_get`、`kalloc`==)
6. 清除COW标记,刷新TLB.如果发生了复制,则将X的引用计数减1,引用计数为0时释放X.(==`kernel/vm.c:cow_alloc`、`kernel/riscv.h`、`kernel/kalloc.c:kfree`==)
7. 恢复用户现场,执行`sret`,CPU回到U态.(此时不执行`sepc+4`,因为原写入指令尚未成功执行.)(==`kernel/trap.c:usertrapret`、`kernel/trampoline.S:userret`==)
8. 重新执行B写入`x=20`的指令.(==CPU硬件、MMU硬件==)
### 知识
##### 标志位
Lab3的PTE不仅记录了PPN,还记录了标志位(==`kernel/riscv.h`、`kernel/vmcore.h`==):

|标志位|含义|
|---|---|
|V|映射是否有效|
|R|是否允许读取|
|W|是否允许写入|
|X|是否允许执行|
|U|是否允许用户态访问|
|COW|是否属于写时复制页|
##### 引用计数
**引用计数(Reference Counting)**: 记录每个物理页被多少份进程持有关系.(==`kernel/kalloc.c`、`kernel/spinlock.c`==)
	`kalloc`: 分配物理页,引用计数=1
	`kref_inc` : 增加引用计数
	`kfree`: 释放一份引用,引用计数-1. 引用计数=0时,释放物理页.
引用计数的实现: 物理页使用位图来记录使用情况,而引用计数则使用`refcnt`数组来存放,每个物理页对应一个16位`uint`.
引用计数与位图由同一把**自旋锁** `kmem.lock` 保护，防止并发修改导致计数错误或提前释放.


##### COW: 优化`fork`
**写时复制（Copy-on-Write）**：创建子进程时，父子进程暂时共享物理页，只有某个进程需要修改共享页时，才为它复制该物理页。(==`kernel/proc.c:proc_fork`、`kernel/vm.c:vmclone`、`kernel/vmcore.h`==)
	父子进程仍然拥有独立的页表，只不过其中的 PTE 暂时指向**相同的物理页**。
 PTE的变化: 当父进程A`fork`出子进程B时:
	`fork`前:
		A: W=1,COW=0.
		物理页: 引用计数=1.
	`fork`后: **B的PTE指向A的物理页**.
		A: W=0,COW=1. (COW打开,写入关闭)
		B: W=0,COW=1.
		物理页: 引用计数=2.

##### `exec`优化
原本的`exec`有个bug: 如果用户在Shell中传递了参数,Shell父进程`fork`出用户程序子进程后,当子进程`exec hi`时,子进程内存会切换为`hi`的内存,旧的内存会被释放,参数不翼而飞.
解决方法: 在释放子进程旧内存前,内核进入S态,把参数用`copyin`复制到**内核缓冲区**,等新程序`hi`的页表和用户栈建立后,内核再将参数字符串和`argv`指针数组放入新的用户栈.(==`user/sh.c`、`kernel/syscall.c:sys_exec`、`kernel/proc.c:build_user_stack`、`proc_exec`==)

### 问题

##### 问题1：如何区分合法的 COW 异常与非法写入？

> `kernel/trap.c`、`kernel/vm.c`

检查地址范围、PTE 有效位、用户访问权限、读权限及 COW 标记。合法 COW 页进行复制或恢复写权限，真正的只读页和非法地址不允许恢复写权限。

##### 问题2：为什么 Trampoline 和 Trapframe 不参与普通 COW？

> `kernel/trampoline.S`、`kernel/proc.c`、`kernel/vm.c`

**Trampoline**：只读，不存在写入需求, 无需复制。

**Trapframe**：保存每个进程独立的寄存器现场，共享会导致现场相互覆盖，设为只读又可能导致陷入时再次发生异常。

##### 问题3：为什么引用计数需要锁保护？

> `kernel/kalloc.c`、`kernel/spinlock.c`

并发修改引用计数可能导致更新丢失，使仍在使用的物理页被提前释放，因此需要自旋锁保护引用计数及物理页位图。

# Lab6
### 目标
在内核和磁盘之间打造一个文件系统,能够读写文件,管理空间,从磁盘加载程序.
### 知识
##### 磁盘空间
###### 磁盘块
在Lab3中,将物理内存划分为4KB物理页,使用位图登记使用情况,`kalloc`分配,`kfree`释放; (==`kernel/kalloc.c`==)
在Lab6中,将磁盘空间划分为若干个1KB的磁盘块,用磁盘位图登记使用情况,`balloc`分配,`bfree`释放. (==`kernel/fs.h`、`kernel/fs.c:balloc`、`bfree`==)
###### 磁盘空间布局
从低到高: 保留块 -> 超级块 -> Log -> Inode -> Bitmap -> Data (==`mkfs/mkfs.c`、`kernel/fs.h`==)
##### 虚拟存储
inode : 一个文件的基本属性数据结构,记录了文件对应的磁盘块位置(位置索引). (==`kernel/fs.h`、`kernel/file.h`==)
直接索引和间接索引: inode中,直接索引记录数据块地址,间接索引指向间接块,间接块再记录多个数据块地址. (==`kernel/fs.h`、`kernel/fs.c:bmap`==)
文件查找的逻辑: **文件路径 → 目录项 → inode → 磁盘块 → 文件内容** (==`kernel/fs.c:namei`、`namex`、`dirlookup`、`bmap`、`readi`==)
文件描述符(FD) : `open`返回FD,用户程序直接根据这个证书访问文件. (==`kernel/sysfile.c:sys_open`、`kernel/proc.h`、`kernel/file.c`、`kernel/file.h`==)

##### read的执行流程
假设用户程序执行 `read(3, buf, 100)`：
1. 执行 `ecall`，利用 Lab 2 的机制陷入内核。 (==`kernel/trap.c`、`kernel/trampoline.S`、`kernel/syscall.c`==)
2. 根据 `FD=3`，在 PCB 中找到对应的内核文件对象。 (==`kernel/sysfile.c:sys_read`、`kernel/proc.h`==)
3. 根据文件对象找到 inode，获取当前文件读取偏移量。 (==`kernel/file.c`、`kernel/file.h`==)
4. 通过 `bmap` 找到对应的磁盘块。 (==`kernel/fs.c:bmap`==)
5. 读取磁盘块中的数据，通过 `copyout` 复制到用户缓冲区。 (==`kernel/fs.c:readi`、`kernel/bio.c:bread`、`kernel/vm.c:copyout`==)
6. 更新文件对象的偏移量，恢复现场并返回 U 态。 (==`kernel/file.c`、`kernel/trap.c:usertrapret`、`kernel/trampoline.S:userret`==)

##### Cache
Cache : 物理内存中对于磁盘块的缓存. 未命中时访问磁盘.本项目15个缓存槽,预留3个缓存槽(个性化参数). (==`kernel/bio.c`、`kernel/buf.h`、`kernel/course_sid.h`、`kernel/log.c`==)
项目采用LFU(最不经常使用)缓存替换算法(个性化参数): 在**引用计数为0**的块中, 淘汰顺序为 访问次数最低 -> 最早装入 .如果淘汰的是脏块，需要先写回磁盘，再重新检查缓存状态. (==`kernel/bio.c:victim`、`lookup`、`bget`、`kernel/course_sid.h`==)
###### Cache的两种锁
- 全局自旋锁: 保证同一个磁盘块在Cache里面只能存在一份副本. (==`kernel/bio.c:bcache.lock`、`kernel/spinlock.c`==)
- 单块睡眠锁(不是自旋锁): 禁止两个进程同时修改同一个Cache块. (==`kernel/buf.h`、`kernel/bio.c`、`kernel/sleeplock.c`==) 

##### WAL
WAL(写前日志) :                                                                                                                                                              文件系统执行修改操作时，先通过 begin_op 开始事务，在内存缓存中完成数据修改，并通过 log_write 登记被修改的块、固定缓存块，防止它们提前被淘汰或写回原位。 (==`kernel/log.c:begin_op`、`log_write`、`kernel/bio.c:bpin`==)

等事务中的操作全部结束后，按照以下顺序提交： (==`kernel/log.c:commit`==)
1. 写日志数据：将修改后的完整磁盘块写入磁盘日志区。 (==`kernel/log.c:write_log`==)
2. 写日志头：记录本次事务修改了哪些磁盘块，标志事务正式提交。 (==`kernel/log.c:write_head`==)
3. 写回原位：将日志区中的新数据复制到磁盘原来的位置。 (==`kernel/log.c:install_trans`、`kernel/bio.c:bunpin`==)
4. 清空日志头：表示事务已经完成，不需要再次恢复。 (==`kernel/log.c:commit`、`write_head`==)

本项目中,日志头块数量为1,日志数据块为31,单次操作失误预留预算为10(个性化参数). (==`kernel/course_sid.h`、`kernel/param.h`、`kernel/log.c`、`mkfs/mkfs.c`==)

##### 硬链接
两个文件名指向同一个inode. (==`kernel/sysfile.c:sys_link`、`kernel/fs.c`==)
inode需要维护:
- nlink : 硬链接指向该文件的引用计数 (==`kernel/fs.h`、`kernel/file.h`、`kernel/sysfile.c`==)
- ref : 内核的引用计数 (==`kernel/file.h`、`kernel/fs.c`==)
只有最后一个硬链接被删除，并且最后一个内核引用也被释放时，才可以回收 inode 和磁盘数据块。 (==`kernel/sysfile.c:sys_unlink`、`kernel/file.c:fileclose`、`kernel/fs.c:iput`、`itrunc`、`bfree`==)

##### exec优化 : 从磁盘加载程序
Lab2中的用户程序提前嵌入内核镜像,Lab5针对参数传递进行了补充,而Lab6则将用户程序以**ELF文件**形式存放在磁盘中,exec从磁盘读取程序并加载到内存. (==`kernel/proc.c:proc_exec`、`load_elf`、`kernel/elf.h`==)
假设 Shell 通过 `fork` 创建了子进程,子进程调用 `exec hi` :
1. 通过路径查找目录项,找到 ELF文件`hi` 的inode. (==`kernel/fs.c:namei`、`namex`、`dirlookup`==)
2. 根据inode, 获取磁盘块,读取ELF文件(包含 程序入口地址,段大小,访问权限). (==`kernel/proc.c:load_elf`、`load_segment`、`kernel/elf.h`、`kernel/fs.c:readi`、`bmap`==)
3. 分配物理页,建立用户页表,将程序代码和数据加载到内存. (==`kernel/proc.c:load_segment`、`kernel/vm.c`、`kernel/kalloc.c:kalloc`==)
4. (Lab5 exec优化)将参数 `copyin` 到内核缓冲区. (==`kernel/syscall.c:sys_exec`、`kernel/vm.c:copyin`、`copyinstr`==)
5. 替换旧用户栈,释放旧资源. (==`kernel/proc.c:proc_exec`、`kernel/vm.c`、`kernel/kalloc.c`==)
6. (Lab5 exec优化)将参数从内核缓冲区 `copyout` 到新的用户栈. (==`kernel/proc.c:build_user_stack`、`kernel/vm.c:copyout`==)

### 问题

##### 问题1：如何保证块缓存的唯一性？如何实现 LFU 淘汰？ (==`kernel/bio.c`、`kernel/buf.h`、`kernel/sleeplock.c`、`kernel/spinlock.c`==)

- **全局自旋锁：**保护缓存槽位、块号、引用计数和访问次数，保证同一个磁盘块只有一份缓存副本。
- **睡眠锁：**保护单个缓存块的数据，允许进程阻塞等待。
- **LFU：**优先使用空槽，否则从引用计数为 0 的缓存块中淘汰访问次数最低的块，次数相同则淘汰最早装入的块。

如果淘汰的是脏块，需要先写回磁盘，再重新检查缓存状态，防止并发产生重复副本。

##### 问题2：WAL 的提交点在哪里？为什么有31个日志数据块，却最多只能固定12个缓存块？ (==`kernel/log.c`、`kernel/bio.c`、`kernel/course_sid.h`、`kernel/param.h`==)

WAL 执行顺序：

**写日志数据 → 写非零日志头 → 写回原位 → 清空日志头。**

提交点为非零日志头落盘。

- 提交前断电：忽略日志，保留旧数据。 (==`kernel/log.c:recover_from_log`==)
- 提交后断电：重放日志，恢复完整的新数据。 (==`kernel/log.c:recover_from_log`、`install_trans`==)

因为缓存只有15个槽位，需要保留3个槽位供磁盘读取和日志搬运使用，因此最多固定12个缓存块，防止缓存耗尽而无法完成事务。

##### 问题3：一级间接块如何扩展文件容量？删除已打开的文件后，何时释放磁盘块？ (==`kernel/fs.h`、`kernel/fs.c:bmap`、`iput`、`itrunc`、`bfree`、`kernel/file.c`、`kernel/sysfile.c`==)

inode 包含12个直接块地址和1个一级间接块地址，每个磁盘块为1024字节，每个块地址占4字节。

最大文件大小：

$$ \left(12+\frac{1024}{4}\right)\times1024 =268\text{ KiB} $$

删除文件时，`unlink` 仅删除目录项并减少硬链接数。

**只有硬链接数&#x20;**`nlink`**&#x20;和内存引用数&#x20;**`ref`**&#x20;均归零，才能真正回收 inode、直接数据块、间接数据块及间接块本身。**