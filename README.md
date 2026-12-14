# OSpracticeA

基于 xv6 RISC-V 的操作系统课程实验项目。`2024302111239-kernel` 是全学期持续开发的个人操作系统代码树，`labs` 保存各实验的图、笔记和报告，`xv6-riscv` 保存完整参考源码，`os-course-labs` 保存课程实验材料与工具。

## 当前状态

| 项目 | 当前进度 |
|---|---|
| Lab 0 | 三张图已按命令主线重画，中文说明与本地 PlantUML 渲染通过 |
| Lab 1 | 启动、串口输出、格式化自检和设计记录已完成；课程评测 `3/3` |
| Lab 2 | 用户态陷入、系统调用、串口接收和 Shell 已接通；退格与逐字输入 `bufstorm` 通过 QEMU 测试 |
| Lab 3 | 物理页配额、Sv39 回滚、段权限、保护页、受控拷贝与 EAGER sbrk 完成；v2 预置修复已接入，官方测试与失败自测通过 |
| Lab 4 | V3 说明书与 v2 包已归档；每进程锁、时钟抢占、休眠唤醒、四个系统调用及 ID 9 两级优先级和 8 tick 老化已完成 |
| Lab 5 | V3 说明书与 v2 包已归档；写时复制、物理页引用计数、参数栈和 `pmc` 观测已完成 |
| Lab 6 | V3 说明书与 v2 包已归档；LFU 块缓存、写前日志、文件系统和磁盘 ELF 加载已完成 |
| Lab 7 | V5 说明书和故障题目生成工具已归档；等待教师分配个人题目 |
| Git 归档 | Lab 0～6 均有提交标签，根目录保存七份对应的实验压缩包 |
| 最近验证 | Lab 6 六阶段断电恢复、文件系统自测与 Lab 1～5 回归通过 |
| 运行环境 | Apple Silicon macOS，QEMU 11.1.1，Homebrew RISC-V ELF 工具链 |
| 下一步 | 按 Lab 6 验收文档现场演示并提交课程包 |

## 构建与启动

当前个人内核使用 Homebrew 的 `riscv64-elf-` 工具链。在项目根目录执行：

```bash
cd 2024302111239-kernel
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy
make CC=riscv64-elf-gcc LD=riscv64-elf-ld OBJCOPY=riscv64-elf-objcopy qemu
```

QEMU 启动后，按 `Control+A`，松开后再按小写 `x` 退出。异常日志、Banner 检查和 Lab 1 统一验收命令记录在 [个人内核 README](./2024302111239-kernel/README) 中。

## 目录结构

```text
OSpracticeA/
├── README.md                         # 项目说明
├── 验收.md                            # 按源码位置组织的个人验收口述笔记
├── 1与5区别                          # 个人比较笔记
├── Lab0-Lab6验收汇总.txt             # Lab 0～6 七份验收资料的原文汇总
├── Lab0-Lab6验收汇总.pdf             # 七份 Markdown 排版生成的 A4 PDF
├── Lab0-Lab6验收汇总（原文简洁版）.pdf # 验收资料补充版本
├── Lab0-Lab6操作系统实践验收口述稿（含终端指令）.pdf # 验收口述稿
├── lab0-2024302111239.zip           # Lab 0 提交标签归档
├── lab1-2024302111239.zip           # Lab 1 提交标签归档
├── lab2-2024302111239.zip           # Lab 2 提交标签归档
├── lab3-2024302111239.zip           # Lab 3 提交标签归档
├── lab4-2024302111239.zip           # Lab 4 提交标签归档
├── lab5-2024302111239.zip           # Lab 5 提交标签归档
├── lab6-2024302111239.zip           # Lab 6 提交标签归档
├── .gitignore                       # Git 忽略规则
├── .vscode/                         # 当前项目的 VS Code 设置
│   └── settings.json                # PlantUML 本地 Java 与实时预览配置
├── AGENTS.md                         # Agent 工作规则与规范入口
├── CLAUDE.md                         # Claude 工作规则与规范入口
├── 内核开发规范.md                    # 累积内核的编码、验证与维护规则
├── 写作规范.md                        # 项目文档写作规则
├── 去AI味写作规范.md                  # 中文文本复审规则
├── .agents/                          # 本地 Skills 集合，由 Git 忽略
├── docs/                             # 课程文档与原始资料包
│   ├── 01-开课指南-环境安装与基线生成.docx
│   ├── 05-学生须知.docx
│   ├── 06-学生环境安装指引.docx
│   ├── 07-学生无gdb调试手册.docx
│   ├── 实验导学授课大纲.docx
│   ├── 开学第一课-第0课与lab0.pptx
│   ├── change_history/               # 按日期维护的项目变更记录
│   │   ├── README.md                 # 变更日期索引
│   │   ├── 2026-09-14.md             # 工作区建立与 Lab 0 记录
│   │   ├── 2026-09-27.md             # Lab 1 验收与 Lab 2 增量包记录
│   │   ├── 2026-09-28.md             # Lab 2 验收与 Lab 0 图纸重画
│   │   ├── 2026-10-19.md             # 资料归档、Lab 3 实现与验收记录
│   │   ├── 2026-10-26.md             # 验收整理、Lab 3 v2 修复与 Lab 4 实现
│   │   ├── 2026-11-09.md             # 验收说明调整与 Lab 5 实现
│   │   ├── 2026-11-30.md             # Lab 6 实现、回归与验收资料
│   │   └── 2026-12-01.md             # 项目资料同步记录
│   └── 原始包/                       # 原始代码和课程材料的压缩备份
│       ├── Archive.zip
│       ├── os-course-labs.zip
│       └── xv6-riscv.zip
├── 2024302111239-kernel/             # 我的操作系统代码树，从 Lab 1 起持续演进
│   ├── kernel/                       # 内核源码与个性化参数
│   ├── README                        # 当前内核目录树、稳定接口和运行方法
│   ├── Makefile                      # 构建和 QEMU 启动入口
│   ├── Makefile.upgrade              # Lab 2 用户程序内嵌规则，课程赠送件
│   ├── build_user.py                 # 用户 ELF 构建与课程测试辅助链接
│   ├── dump_pagetable-ABI.md          # Lab 3 页表输出规范，课程赠送件
│   ├── dump-callpoint-ABI.md          # Lab 3 页表重放接入说明，课程赠送件
│   ├── check_expect.py               # Banner 输出格式自检
│   ├── expect_banner.txt             # Lab 1 预期 Banner
│   ├── 我的参数.txt                   # 学号派生的各实验参数
│   ├── 个人理解.md                    # 启动过程的个人学习笔记
│   ├── user/                          # 用户程序、课程测试与本地输入钩子
│   ├── mkfs/                          # 课程磁盘镜像制作工具
│   ├── doc/lab6/                      # 六阶段断电恢复记录
│   ├── tests/                         # Lab 2 官方用户态测试
│   └── support/                       # Lab 2 串口输入测试工具
├── labs/                             # 各实验的文档材料
│   ├── 基础知识.md                    # 操作系统基础知识笔记
│   ├── lab0/                         # Lab 0 三张图的 PlantUML 源码和 PNG、分析与报告
│   │   └── lab0-实验说明书-学生版.docx
│   ├── lab1/                         # Lab 1 设计、验收、两张图的源码和 PNG、测试
│   │   └── lab1-实验说明书-学生版.docx
│   ├── lab2/                         # Lab 2 设计、验收、陷入图源码和 PNG、测试
│   │   ├── lab2-实验说明书-学生版.docx
│   │   └── lab2-验收参考.docx
│   ├── lab3/                         # Lab 3 内存管理设计与验收
│   │   ├── lab3-实验说明书-学生版-V3.1.docx
│   │   ├── lab3.md                   # 实施计划、要求与验收对应表
│   │   ├── lab3设计文档.md            # 页所有权、映射事务、布局与现场问答
│   │   ├── lab3验收.md                # 演示命令、目的与机理、三题问答
│   │   ├── 01-用户地址空间.puml        # 首个 sh 的页表和权限图源
│   │   ├── 01-用户地址空间.png         # 地址空间图
│   │   ├── 02-映射回滚.puml            # 页表事务与失败清理图源
│   │   ├── 02-映射回滚.png             # 回滚流程图
│   │   ├── test_lab3.py              # QEMU 内存、陷阱与原版串口测试
│   │   └── uart-storm.txt            # 官方串口脚本的测试会话
│   ├── lab4/                         # Lab 4 调度设计与验收
│   │   ├── lab4-实验说明书-学生版-V3.docx
│   │   ├── lab4-v2-20261009.zip     # 课程增量包原件
│   │   ├── lab4.md                   # 要求与逐项验收对应
│   │   ├── lab4设计文档.md            # 锁、切换、老化与系统调用设计
│   │   ├── lab4验收.md                # 现场命令、目的与机理、三个问题
│   │   ├── 01-进程状态机.puml          # 进程状态和锁交接图源
│   │   ├── 01-进程状态机.png           # 进程状态图
│   │   └── test_lab4.py              # 官方 bench、ID 9 与旧页表回归
│   ├── lab5/                         # Lab 5 写时复制与参数栈
│   │   ├── lab5-实验说明书-学生版-V3.docx
│   │   ├── lab5-v2-20261109.zip     # 课程增量包原件
│   │   ├── lab5.md                   # 要求与逐项验收对应
│   │   ├── lab5设计文档.md            # COW、引用计数与参数栈设计
│   │   ├── lab5验收.md                # 现场命令、目的与机理、三个问题
│   │   ├── 01-COW三阶段.puml          # 写时复制状态图源
│   │   ├── 01-COW三阶段.png           # 写时复制状态图
│   │   └── test_lab5.py              # 课程测试、综合测试与 Shell 恢复
│   ├── lab6/                         # Lab 6 文件系统、日志与断电恢复
│   │   ├── lab6-实验说明书-学生版-V3.docx
│   │   ├── lab6-v2-20261111.zip     # 课程增量包原件
│   │   ├── lab6.md                   # 实施计划、要求与验证对应
│   │   ├── lab6设计文档.md            # 缓存、日志、文件与 ELF 装载设计
│   │   ├── lab6验收.md                # 演示命令、目的与机理、三个问题
│   │   ├── lab6自测记录.md            # 缓存、日志和六阶段断电测试记录
│   │   └── test_lab6.py              # 隔离镜像回归与断电测试
│   └── lab7/                         # Lab 7 课程原始材料
│       ├── lab7-实验说明书-学生版-V5.docx
│       └── gen_lab7_faults.py.zip    # 故障题目生成工具原件
├── xv6-riscv/                        # 完整的 xv6 RISC-V 参考源码
│   ├── kernel/                       # 内核源码
│   ├── user/                         # 用户程序与用户态库
│   ├── mkfs/                         # 文件系统镜像生成工具
│   ├── Makefile                      # xv6 构建和运行入口
│   └── README                        # xv6 官方说明
├── os-course-labs/                   # 课程实验生成与验收工具
│   ├── baselines/                    # 课程包附带的 Lab 1 示例基线
│   ├── gifts/                        # Lab 2 至 Lab 6 的预置支撑代码
│   ├── pack_manifests/               # 各实验包的内容清单与接口约定
│   ├── packs/                        # 已生成的 Lab 2 至 Lab 6 增量包
│   └── tools/                        # 基线生成、打包、评测和故障题库工具
├── preflight.py                      # RISC-V 工具链与 QEMU 环境预检
└── monpeek.py                        # 无 GDB 时查看 QEMU 寄存器状态
```

其中，日常完成实验时使用 `docs/` 查看公共课程资料，在 `labs/labN/` 查看对应实验说明书、设计图、笔记、测试记录和报告，并在 `2024302111239-kernel/` 中逐轮开发操作系统。`xv6-riscv/` 用于阅读参考实现，`os-course-labs/` 用于生成和检查课程实验材料。

Lab 1～6 均按当前内核验收，各份验收文档依次列出终端输入、实验目的与机理、三题问答：[Lab 1](./labs/lab1/lab1验收.md)、[Lab 2](./labs/lab2/lab2验收.md)、[Lab 3](./labs/lab3/lab3验收.md)、[Lab 4](./labs/lab4/lab4验收.md)、[Lab 5](./labs/lab5/lab5验收.md)和 [Lab 6](./labs/lab6/lab6验收.md)。Lab 0 的对应内容见 [Lab 0 讲解](./labs/lab0/lab0.md)，文件系统的具体设计见 [Lab 6 设计文档](./labs/lab6/lab6设计文档.md)。

七份 `labN-2024302111239.zip` 从各自的 `labN-submit` 标签导出并由 Git 管理。Lab 0 的标签补建在历史提交 `6ab662f`，该版本已包含三张图及说明，提交时间晚于 Lab 1 和 Lab 2。Lab 2 的提交标签早于退格修复，历史压缩包保留当时的版本，现场验收使用当前内核与验收文档。带 `提交-` 前缀的旧 Lab 5 和 Lab 6 压缩包保留在本机。
