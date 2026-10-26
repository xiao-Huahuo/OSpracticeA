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

  /* medeleg 委托异常，mideleg 委托中断；委托后 S 态内核才能通过自己的陷阱入口处理它们。
   * stvec 暂指向已对齐的 strap 占位入口，正式分发入口由后续 trapinit 安装。 */
  w_medeleg(r_medeleg() | MEDELEG_SUPERVISOR);
  w_mideleg(r_mideleg() | MIDELEG_SUPERVISOR);
  w_stvec((uint64)strap);

  /* satp=0 选择 Bare 模式，此阶段地址直接对应物理地址，kernel_main 稍后建立 Sv39 页表。
   * sfence.vma 清理本 hart 的旧地址翻译缓存，避免沿用与当前模式不一致的 TLB 条目。 */
  w_satp(0);
  sfence_vma();

  /* PMP 物理权限的 0x0f 中 R/W/X 均为 1，A=(0x0f>>3)&3=1，对应 TOR（上界匹配）模式。
   * 第 0 项下界为 0，配置上界覆盖当前 RAM 与设备，授予后续 S 态取指和访存所需的物理许可。 */
  w_pmpaddr0(0x3fffffffffffffull);
  w_pmpcfg0(0xf);

  /* STCE 允许 S 态使用 stimecmp，ADUE 允许硬件更新页表 A/D 位；mcounteren 的 TM 位开放时间读取。
   * 设置首次时钟比较值，后续每次时钟中断由 trap.c 重新安排下一次时刻。 */
  w_menvcfg(r_menvcfg() | MENVCFG_STCE | MENVCFG_ADUE);
  w_mcounteren(r_mcounteren() | 2);
  w_stimecmp(r_time() + 1000000ULL * LAB2_TICK);

  /* 前置配置齐备后执行 mret：CPU 根据 MPP 进入 S 态，并跳到 mepc 指定的 kernel_main。
   * 这里使用 volatile 保证编译器保留这条控制硬件执行状态的汇编指令。 */
  asm volatile("mret");
  for (;;)
    ;
}
