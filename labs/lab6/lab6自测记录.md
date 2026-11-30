# Lab 6 自测记录

## 缓存与日志

在 `2024302111239-kernel/` 中执行：

```text
make clean
make -j4 CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy LAB6_SELFTEST=1
python3 ../labs/lab6/test_lab6.py --selftest
```

实际输出：

```text
lab6: bio selftest PASS hit lfu dirty
lab6: log selftest PASS absorption commit
Lab 6 cache and log selftests: PASS
```

缓存自测比较实际磁盘读取次数，检查 LFU 被淘汰块并重读脏块数据。日志自测在一笔事务中重复登记同一块五次，检查仅占一个日志项，再绕过缓存直接重读磁盘上的数据。

## 文件系统与断电恢复

正常构建后运行 `python3 ../labs/lab6/test_lab6.py`，实际输出：

```text
Lab 6 files, links and on-disk block recovery: PASS
Lab 6 concurrent file access: PASS
Lab 6 crash stage 0: PASS
Lab 6 crash stage 1: PASS
Lab 6 crash stage 2: PASS
Lab 6 crash stage 3: PASS
Lab 6 crash stage 4: PASS
Lab 6 crash stage 5: PASS
```

测试在独立的磁盘镜像副本上运行，`fstest` 完成后关机核对位图，逐字节比较结果与运行前相同。`fstest` 覆盖 16 KB 文件的读写与删除，检查硬链接及打开文件的延迟释放，同时验证目录路径和错误 ELF 的 `exec` 回滚。断电后实际读取的内容记录在 [崩溃状态表](../../2024302111239-kernel/doc/lab6/crashmap.md)。

## 前序回归

Lab 1 至 Lab 5 的 QEMU 测试均通过。Lab 3 的 `memcap` 连续两轮各分配并释放 2035 块，条件编译测试覆盖物理页耗尽与 COW 回滚，并核对磁盘 `exec` 失败后旧空间仍然保留。Lab 5 的 `zerocopy` 复制增量为 1，`cowpair` 增量为 2，配额测试完成 139 次复制。

原版串口脚本的所有 `EXPECT` 检查通过，脚本仍输出此前已记录的 `boot TIMEOUT` 提示符误报。单核范围内的回归结果见各实验测试程序，多 hart 的页表同步与跨核 TLB 刷新未在本次验证。
