/* S 态初始化主线：建立内核可见的内存映射，保留 Lab 1 输出，再接通陷阱、控制台和首进程。
 * 此时还在启动 hart 上执行，scheduler 启动后才开始运行用户态 Shell。 */
#include "types.h"
#include "riscv.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

/* 长字符串自检使用固定文本重复拼接，用来检查格式化输出是否截断或越界。
 * 相邻字符串由 C 编译器直接合并，运行时无需另行分配拼接缓冲区。 */
#define LONG_BLOCK "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

/* 初始化顺序有依赖：先有页分配和内核页表，才能创建进程页表、trapframe 与内核栈。
 * 启动输出是历史验收接口，先打印规定内容，再进入本轮交互流程。 */
/* 【Lab1·kernel_main / 内核页表 / Banner】mret 进入 S 态后由这里接管，
 * 说明早期启动配置已经完成。
 * 先初始化物理页分配器并建立内核页表，再安装页表、输出验收 Banner，随后准备中断和设备。
 * 最后进入进程调度；需要睡眠的磁盘挂载不在最早的无进程阶段直接执行。 */
void
kernel_main(void)
{
  extern char kernel_end[];
  pagetable_t table;

  /* kernel_end 标出内核镜像末尾，kinit 从它之后接管空闲物理页，避免把自身代码或 BSS 再分配。
   * vmkernel 建立 RAM、设备及跳板映射；失败时停在这里，防止带着空页表继续启动。 */
  kinit((uint64)kernel_end);
  table = vmkernel();
  if (table == 0) {
    kprintf("lab2: kernel mapping failed\n");
    for (;;)
      asm volatile("wfi");
  }
  /* 把根页表编码为 satp 的 Sv39 模式与物理页号，写入后立即刷新 TLB。
   * 内核采用 RAM 恒等映射，因此打开分页后，当前 PC、栈和正在访问的数据仍能正确定位。 */
  w_satp(vmsatp(table));
  sfence_vma();

  /* 【Lab1·Banner 行协议】因为验收程序需要自动确认内核已启动，kernel_main 必须按固定格式打印学号和校验值。
   * kprintf 经 consoleputc 从 UART 输出该行，脚本才能可靠识别，而不是凭肉眼判断内核是否成功启动。 */
  kprintf("OSLAB1 sid=%ld mod97=0x%x\n", (long)COURSE_SID,
          (uint)(COURSE_SID % 97));
  kprintf("SELFTEST zero=%d min=%d max=%d hex=0x%x empty=[%s]\n",
          0, (-2147483647 - 1), 2147483647, 0xffffffffU, "");
  kprintf("SELFTEST long=[%s]\n", LONG_BLOCK LONG_BLOCK LONG_BLOCK LONG_BLOCK
                               LONG_BLOCK LONG_BLOCK LONG_BLOCK LONG_BLOCK);

  /* 保留 Lab 1 的前三行输出后，再验证真实物理页的引用计数与最后一次释放。 */
  kref_selftest();

/* 内存自测包含从磁盘加载程序的失败回滚，移到首进程完成磁盘初始化后执行。 */
  trapinit();
  consoleinit();
  /* 这些初始化只建立内存状态与设备队列，真正读取磁盘留给有进程上下文的 forkret。 */
  binit();
  iinit();
  fileinit();
  virtio_disk_init();
  procinit();
  scheduler();
}
