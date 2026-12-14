/* M 态启动配置：为 S 态内核准备目标入口、内存许可和时钟，最后由 mret 转交执行权。
 * 本函数由 entry.S 在有效启动栈上调用；它设置的 CSR 是 CPU 控制状态，不是普通内存变量。 */
#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "course_sid.h"

/* 具名位掩码说明每一次读改写的硬件含义：MIE/MPIE 控制机器中断，委托掩码选择 S 态接管事件。
 * 使用按位清除与置位保留无关字段，避免写死整个状态寄存器而丢失已有设置。 */
#define MSTATUS_MIE  (1L << 3)
#define MSTATUS_MPIE (1L << 7)
#define MEDELEG_SUPERVISOR 0xffffL
#define MIDELEG_SUPERVISOR ((1L << 1) | SIE_STIE | SIE_SEIE)

extern void strap(void);

/* 完成 M→S 切换前的配置清单；mret 的目标权限来自 mstatus.MPP，目标地址来自 mepc。
 * 本函数按设计直接进入 kernel_main；尾部循环只防止控制流意外从启动函数返回。 */
/* 【Lab1·start / PMP / satp / mret】entry.S 建好栈后进入这里，
 * CPU 仍在 M 态，需要先为 S 态内核铺好运行条件。
 * 先指定 mret 返回到 kernel_main 且目标权限为 S，再委托异常中断、关闭分页、配置物理访问许可与时钟。
 * 最后执行 mret，硬件才真正从 M 态跳入 S 态，并开始运行 kernel_main。 */
void
start(void)
{
  uint64 status = r_mstatus();

  /* 先关闭 MIE/MPIE/SIE 并令 MPP=S，再把 kernel_main 的地址写入 mepc。
   * 设置 MPP 只是在准备返回目标，真正离开 M 态要等最后执行 mret。 */
  status &= ~(MSTATUS_MPP_MASK | MSTATUS_MIE | MSTATUS_MPIE | SSTATUS_SIE);
  status |= MSTATUS_MPP_S;
  w_mstatus(status);
  w_mepc((uint64)kernel_main);
  /* 课程当前只启动 hart 0；tp 保存 CPU 下标，进程锁的中断嵌套据此找到自己的 cpu 结构。 */
  w_tp(0);

  /* 【Lab1·异常委托】进入 S 态的内核需要自己处理中断和异常，不能继续把所有事件都留在 M 态。
   * 这里设置异常与中断委托寄存器，并预置 S 态陷阱入口，后续再安装正式处理函数。 */
  w_medeleg(r_medeleg() | MEDELEG_SUPERVISOR);
  w_mideleg(r_mideleg() | MIDELEG_SUPERVISOR);
  w_stvec((uint64)strap);

  /* 【Lab1·satp=0】此时 Sv39 页表还没建立，CPU 不能用一个不存在的页表进行地址翻译。
   * 先关闭分页并同步地址翻译缓存；进入 kernel_main 后才创建真正的内核页表。 */
  w_satp(0);
  sfence_vma();

  /* 【Lab1·PMP】S 态内核马上需要访问 RAM 和 UART 等设备，M 态必须先允许这些物理地址访问。
   * 这里配置物理内存保护的访问范围及读写执行许可，否则 mret 之后可能连取指或设备访问都失败。 */
  w_pmpaddr0(0x3fffffffffffffull);
  w_pmpcfg0(0xf);

  /* STCE 允许 S 态使用 stimecmp，ADUE 允许硬件更新页表 A/D 位；mcounteren 的 TM 位开放时间读取。
   * 设置首次时钟比较值，后续每次时钟中断由 trap.c 重新安排下一次时刻。 */
  w_menvcfg(r_menvcfg() | MENVCFG_STCE | MENVCFG_ADUE);
  w_mcounteren(r_mcounteren() | 2);
  w_stimecmp(r_time() + 1000000ULL * LAB2_TICK);

  /* 【Lab1·mret】前面修改 mstatus 只是写好“将返回 S 态”的条件，CPU 仍然处于 M 态。
   * 执行 mret 后硬件按照 MPP 切换到 S 态，PC 跳到 mepc 指定的 kernel_main。 */
  asm volatile("mret");
  for (;;)
    ;
}
