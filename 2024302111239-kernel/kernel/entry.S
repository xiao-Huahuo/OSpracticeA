/* Lab 1 上电入口：在 M 态为启动 hart 清零 BSS、准备栈，再调用 C 函数 start。
 * 当前只让 hart 0 执行初始化；其余 hart 停驻，防止同时清内存或共用同一启动栈。 */
#include "course_sid.h"

/* 把指令放入代码段，并导出链接脚本指定的入口 _entry；4 字节对齐满足启动与陷阱入口要求。
 * 这些汇编指示交给汇编器处理，CPU 实际从 _entry 标签下的第一条指令开始执行。 */
  .section .text
  .globl _entry
  .balign 4
_entry:

  /* 先清除 mstatus.MIE，再清空机器中断使能寄存器 mie，避免启动环境尚未准备好就进入中断。
   * mhartid 是硬件线程编号；非 0 的 hart 转到 park，只有启动 hart 继续初始化。 */
  csrci mstatus, 8
  csrw mie, zero
  csrr t0, mhartid
  bnez t0, park

  /* mtvec 保存 M 态陷阱入口地址；la 取 mtrap 的地址，csrw 把它写入控制寄存器。
   * 早期意外发生时先停在 mtrap，保留故障现场，后续 start 再配置 S 态异常委托。 */
  la t0, mtrap
  csrw mtvec, t0

  /* 清零 BSS，保证需要零初值的全局/static 变量在 C 代码运行前已初始化。
   * t0/t1 保存 [bss_start, kernel_end) 两端地址；la 取得地址，尚未读取地址中的内容。 */
  la t0, bss_start
  la t1, kernel_end
/* 逐字节清零：bgeu 无符号比较地址，达到终点即退出；sb 把常量 zero 写入 t0 所指字节。
 * addi 推进一个字节，j 返回检查；终点只参与比较，实际清零范围严格保持为 [bss_start,kernel_end)。 */
clear_bss:
  bgeu t0, t1, bss_done
  sb zero, 0(t0)
  addi t0, t0, 1
  j clear_bss
/* sp 是栈指针，stack0_top 是预留栈的高地址边界；栈向低地址增长，所以从这里开始使用。
 * call 保存返回地址到 ra 并进入 start()；此时仍在 M 态，权限切换由 start 中的 mret 完成。 */
bss_done:
  la sp, stack0_top
  call start

/* 其他 hart 在此执行等待中断指令 wfi，醒来后仍回到原处；本轮没有为它们建立独立执行环境。
 * 停驻是当前课程单 hart 启动设计的一部分，调度器运行的是进程，与这里的硬件线程不同。 */
park:
  wfi
  j park

/* M/S 两个早期陷阱入口分别自循环，避免异常发生后继续执行不确定的地址。
 * .balign 4 保证向量低两位满足地址对齐；正式 S 态向量稍后由 trapinit 接管。 */
  .balign 4
  .globl mtrap
mtrap:
  j mtrap

  .balign 4
  .globl strap
strap:
  j strap

/* BSS 中只预留空间，启动时由上面的循环清零；栈容量读取学号参数 LAB1_STACK_KB。
 * stack0_top 位于预留区末端，并保持 16 字节对齐，满足 RISC-V 函数调用对栈的要求。 */
  .section .bss
  .balign 16
  .globl bss_start
bss_start:
stack0:
  .space LAB1_STACK_KB * 1024
  .balign 16
stack0_top:
