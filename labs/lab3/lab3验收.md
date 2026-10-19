# Lab 3 验收过程

本流程使用 master 上的 Lab 3 内核。用户程序名在 QEMU 的 `sh>` 后输入，make、Python 和 Git 命令在宿主机终端执行。页表设计及三题问答见 [Lab 3 设计文档](./lab3设计文档.md)。

## 现场运行

1. 打开 VS Code 终端，进入当前内核，清理并启动：

   ```bash
   cd /Users/slumpyfufu/Desktop/Projects/OSpracticeA
   git switch master
   cd 2024302111239-kernel
   make clean
   make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
   ```

   屏幕先显示原来的个人 Banner 和两行 SELFTEST，接着输出一个 `DUMP-PAGETABLE` 块，最后出现 `sh>`。编译时保留课程内核链接脚本的 `LOAD segment with RWX permissions` 提示，其依据写在设计文档的内核映射部分。

2. 沿着首次 dump 解释地址与权限。首个 sh 的 `va=0x0` 为 `perm=r-xu`，`va=0x1000` 为 `perm=rw-u`，`va=0x4000` 为用户栈；`0x2000` 与 `0x3000` 两项缺席，表示两页无效 guard。顶部 trapframe 为 `rw--`，trampoline 为 `r-x-`。物理地址以本次运行的输出为准。

   按 Control+P 重放当前进程页表。屏幕先显示 `MEMORY free=... managed=... pid=1`，再显示 dump。代码页的 `ad=a-` 和栈页的 `ad=ad` 来自硬件实际更新；首次进入用户态前打印的 A/D 均为 `--`。重放后 Shell 仍等待键盘输入。

3. 检查旧行为：输入 `hix`，按一次退格再按回车，运行 hi 并回到提示符；输入 `badecall`，看到 `TEST-1 PASS`；输入 `badptr`，看到 `BADPTR PASS`。

4. 输入 `badaccess`。两次非法访存会分别显示用户陷阱信息，随后看到：

   ```text
   TEST-3a PASS: wild write killed (status=-1)
   TEST-3b PASS: beyond-sbrk access killed (status=-1)
   sh>
   ```

   第一项写入只读代码地址 0，第二项读取超出 sbrk 范围的页面。父进程回收异常子进程后，Shell 继续运行。

5. 输入 `vmcheck`。出现两页 guard 的读写检查、fork 隔离检查和 `CROSS-PAGE-WRITE` 后，程序显示 `VMCHECK read ready` 并等待输入。此时输入：

   ```text
   copyin-ok
   ```

   按回车后，程序完成跨页 read、跨页程序名、失败 exec、OOM 保持原堆边界、堆收缩与清零再分配检查，显示 `VMCHECK copies and sbrk PASS`、`VMCHECK PASS`，回到提示符。

6. 按 Control+P 记下空闲页数，再输入 `memcap`。成功输出形如：

   ```text
   TEST-4 PASS: OOM returned error after 2037 chunks; existing alloc intact; kernel alive
   sh>
   ```

   2037 是本次构建的实测块数，验收检查 PASS、已有数据完好和 Shell 存活。再次按 Control+P，空闲页数应恢复到本步骤分配之前的数值。再运行一次 memcap，可检查重复耗尽与回收。

7. 输入 `bgspin`，它把官方 spin 留在后台运行并让 Shell 恢复。随后输入 hi，能在 spin 输出期间看到 hi 的消息及新的提示符。演示完成后，按 Control+A，松开后再按小写 x 退出 QEMU。

8. 在同一个内核目录再次执行启动命令：

   ```bash
   make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
   ```

   新一轮冷启动仍显示原 Banner、两行 SELFTEST、初始页表和 `sh>`。按 Control+A 后再按 x 退出。

## 自动测试与失败回滚

在内核目录执行：

```bash
python3 ../labs/lab3/test_lab3.py
python3 ../labs/lab2/test_lab2.py
python3 ../labs/lab1/test_lab1.py
python3 ../labs/lab3/test_lab3.py --uart
```

前三条分别检查 Lab 3 内存与陷阱、旧 Lab 2 交互、Lab 1 输出，均应显示 PASS。Lab 3 测试会运行官方 badaccess、两次 memcap、跨页自测与后台并发，并核对页表结构、硬件 A/D、回收前后计数和异常种类。

`--uart` 原样调用课程 `support/inject_uart.py`。它按官方 Lab 2 验收参考临时创建 1 MB 哑盘，检查 hi、badecall、bufstorm、512 字节超长输入后的恢复，以及 spin 时的字符响应，结束后清理本次创建的哑盘与日志。原脚本会报告官方文档注明的 `boot TIMEOUT` 误报；应看到所有 EXPECT 为 PASS，最终 `Lab 3 unchanged course UART script/log: PASS`。

核对完正常构建后，单独运行条件编译的内核失败自测：

```bash
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy LAB3_SELFTEST=1
python3 ../labs/lab3/test_lab3.py --selftest
```

该版本从真实分配器取尽空闲页，验证页对齐、升序、清零、配额和计数守恒；映射仅余 0～3 页时验证回滚及旧空表保留；随后检查 clone、跨页权限拒绝和 exec OOM。终端应依次出现各项 `MEMTEST ... PASS`，最后为 `MEMTEST PASS free=... managed=...`。

正式验收使用关闭自测宏的内核，切回时重新干净构建：

```bash
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy
```

## 历史验收与归档

当前 Lab 3 内核已通过旧 Lab 2 自动回归。按 Lab 2 原输出和源码单独验收时，采用 [lab2验收.md](../lab2/lab2验收.md) 的历史分支切换步骤；该分支保留退格与整行输入修复，结束后返回 master。

本轮代码验证后标记 `lab3-submit`。在内核目录清理构建产物，再从仓库根目录按官方说明导出整个提交：

```bash
make clean
cd ..
git rev-parse --verify refs/tags/lab3-start
git rev-parse --verify refs/tags/lab3-submit
git archive --format=zip -o 提交-lab3-2024302111239.zip lab3-submit
```

压缩包包含该提交中的个人内核、实验文档和课程材料。现场还需解释映射回滚时的页所有权、guard 缺页终止路径、配额传递与三道问答，逐项检查记录保存在 [lab3.md](./lab3.md)。
