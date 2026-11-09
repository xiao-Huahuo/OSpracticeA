# Lab 5 实施与验收对应

本实验依据 `lab5-实验说明书-学生版-V3.docx` 与 `lab5-v2-20261109.zip`，在 Lab 4 累积内核上实现写时复制和 `exec` 参数栈。学号参数为 `LAB5_REFCNT_SCHEME=0`、`LAB5_COW_BUDGET=135`、`LAB5_KILL_SEMANTICS=1`，实现读取课程头文件中的参数，课程赠送件与参考 xv6 保持原字节。

## 要求与检查点

| 要求 | 实现位置 | 验证方式 | 状态 |
| --- | --- | --- | --- |
| 归档说明书和增量包 | `labs/lab5/` | SHA-256 与用户原件一致，ZIP 完整性检查通过 | 已完成 |
| 合并只读接口、Shell 和测试 | 个人内核 `kernel/`、`user/`、`Makefile` | 包内原字节比较，干净构建，`sh`、`hi`、`bench` 运行 | 已完成 |
| 物理页引用计数与 `pmc` | `kalloc.c`、`syscall.c` | 分配、共享三次引用、递减回收及 `pmc` 边界 | 待实现 |
| 方案 0 的 COW 与 RSW 两位 | `vm.c`、`vmcore.h` | 两路及三路共享的 PTE 和引用计数，映射失败回滚 | 待实现 |
| 写缺页、独占恢复和受控拷贝 | `trap.c`、`vm.c` | `cowpair`、只读代码写入、`copyout` 及跨页失败 | 待实现 |
| 单进程配额与终止语义 | `proc.h`、`vm.c`、`trap.c` | 超过预算只告警一次并继续复制，终止标志按学号处理 | 待实现 |
| `exec` 参数与新用户栈 | `syscall.c`、`proc.c`、个人 Shell 输入钩子 | `echo hi`、指针与字符串边界、16 字节对齐和失败回滚 | 待实现 |
| 课程测试及个人综合测试 | `user/`、`labs/lab5/test_lab5.py` | `zerocopy`、`cowpair`、`echo hi`、`cowtest` | 待实现 |
| 旧实验回归 | `labs/lab1`～`labs/lab4` | `bench`、串口、`badaccess`、`memcap`、页表和失败自测 | 待验证 |
| 设计、验收和汇总资料 | `labs/lab5/`、根目录 TXT/PDF、README | 官方题目、状态图、链接、章节顺序和 PDF 逐页检查 | 待实现 |

## 实施顺序

1. 按包内说明接入课程原件，保留个人 Shell 退格钩子 → 字节比较、干净构建、Lab 4 冒烟并建立 `lab5-start`。
2. 改造分配器引用计数与 COW 页表、缺页和受控拷贝 → 内核计数自测、课程 `cowpair` 与回滚检查。
3. 装配 `exec` 参数栈，补齐配额、终止语义和个人综合测试 → `echo hi`、`zerocopy`、`cowtest`。
4. 运行 Lab 1～4 回归并完善中文注释、设计/验收文档和汇总 → QEMU 测试、文档链接及 PDF 页数核对。
