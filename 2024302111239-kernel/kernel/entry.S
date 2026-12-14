/* Lab 1 上电入口：在 M 态为启动 hart 清零 BSS、准备栈，再调用 C 函数 start。
 * 当前只让 hart 0 执行初始化；其余 hart 停驻，防止同时清内存或共用同一启动栈。 */
#include "course_sid.h"

/* 把指令放入代码段，并导出链接脚本指定的入口 _entry；4 字节对齐满足启动与陷阱入口要求。
 * 这些汇编指示交给汇编器处理，CPU 实际从 _entry 标签下的第一条指令开始执行。 */
  /* 【Lab1·_entry / BSS / 内核启动栈】CPU 刚进入 0x80000000 时还没有 C 语言运行环境，
   * 不能直接调用内核主函数。
   * 入口先关闭机器中断、仅让 hart 0 启动，随后清零 BSS，设置初始栈指针 sp，再调用 start()。
   * 这里仍是 M 态；真正的权限切换留给 start.c 配置完 CPU 后执行 mret。 */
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

  /* 【Lab1·BSS 清零】未初始化的全局变量在 C 语言里必须从零开始，但刚加载的内核不能假定这片内存天然为零。
   * 因此用链接脚本提供的起止地址遍历 BSS，把对应字节清零，然后才开始运行 C 函数。 */
  la t0, bss_start
  la t1, kernel_end
/* 逐字节清零：bgeu 无符号比较地址，达到终点即退出；sb 把常量 zero 写入 t0 所指字节。
 * addi 推进一个字节，j 返回检查；终点只参与比较，实际清零范围严格保持为 [bss_start,kernel_end)。 */
clear_bss:
  bgeu t0, t1, bss_done
  sb zero, 0(t0)
  addi t0, t0, 1
  j clear_bss
/* 【Lab1·4KB 启动栈】调用 C 函数需要栈，entry.S 在内存中预留启动栈并把 sp 放在栈顶。
 * 栈向低地址增长；设置好 sp 后 call start，后面的权限切换在 start() 完成。 */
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

/* 【Lab1·4KB 启动栈】因为最早调用 C 函数时还没有进程内核栈，这里从 BSS 预留独立的 4KB 启动栈。
 * 设置 sp 到 stack0_top 后，函数调用才能安全保存临时数据；等进程创建后再使用各自的内核栈。 */
  .section .bss
  .balign 16
  .globl bss_start
bss_start:
stack0:
  .space LAB1_STACK_KB * 1024
  .balign 16
stack0_top:
