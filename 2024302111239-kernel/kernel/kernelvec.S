/* S 态内核中断入口：沿用当前内核页表与内核栈，保存寄存器后调用 C 分发函数 kerneltrap。
 * 内核执行可在任意指令间被打断，因此保存范围大于普通函数调用；用户陷入另走官方 trampoline。 */
  .section .text
  .globl kernelvec
  .balign 4
kernelvec:
  /* 在当前栈上留 256 字节保存 30 个寄存器，并保持栈的 16 字节对齐；zero 恒为 0，无需保存。
   * 原 sp 由返回时加回相同长度恢复，故保存区内也无需再存一份 sp。 */
  addi sp, sp, -256
  sd ra, 0(sp)
  sd gp, 8(sp)
  sd tp, 16(sp)
  sd t0, 24(sp)
  sd t1, 32(sp)
  sd t2, 40(sp)
  /* 保存 s 寄存器与参数寄存器，包含 C 调用通常会改写的 a/t 寄存器；各偏移与恢复区一一对应。
   * 这些数值属于被中断的内核现场，恢复后原代码才能像中断发生前一样继续执行。 */
  sd s0, 48(sp)
  sd s1, 56(sp)
  sd a0, 64(sp)
  sd a1, 72(sp)
  sd a2, 80(sp)
  sd a3, 88(sp)
  sd a4, 96(sp)
  sd a5, 104(sp)
  sd a6, 112(sp)
  sd a7, 120(sp)
  sd s2, 128(sp)
  sd s3, 136(sp)
  sd s4, 144(sp)
  sd s5, 152(sp)
  sd s6, 160(sp)
  sd s7, 168(sp)
  sd s8, 176(sp)
  sd s9, 184(sp)
  sd s10, 192(sp)
  sd s11, 200(sp)
  sd t3, 208(sp)
  sd t4, 216(sp)
  sd t5, 224(sp)
  sd t6, 232(sp)
  /* 寄存器保存完整后才调用 C 函数；kerneltrap 自行保存/恢复 sepc 与 sstatus 并完成设备分发。
   * 返回后按相同偏移取回所有寄存器，避免把处理函数产生的临时值泄漏给原执行流。 */
  call kerneltrap
  ld ra, 0(sp)
  ld gp, 8(sp)
  ld tp, 16(sp)
  ld t0, 24(sp)
  ld t1, 32(sp)
  ld t2, 40(sp)
  /* 恢复使用与上面保存完全相同的布局，既恢复被调用者保存寄存器，也恢复参数和临时寄存器。
   * 这里仍使用原来的内核页表，整个中断处理期间没有地址空间切换。 */
  ld s0, 48(sp)
  ld s1, 56(sp)
  ld a0, 64(sp)
  ld a1, 72(sp)
  ld a2, 80(sp)
  ld a3, 88(sp)
  ld a4, 96(sp)
  ld a5, 104(sp)
  ld a6, 112(sp)
  ld a7, 120(sp)
  ld s2, 128(sp)
  ld s3, 136(sp)
  ld s4, 144(sp)
  ld s5, 152(sp)
  ld s6, 160(sp)
  ld s7, 168(sp)
  ld s8, 176(sp)
  ld s9, 184(sp)
  ld s10, 192(sp)
  ld s11, 200(sp)
  ld t3, 208(sp)
  ld t4, 216(sp)
  ld t5, 224(sp)
  ld t6, 232(sp)
  /* 撤销本入口申请的保存区，使 sp 回到中断前的位置；sret 按已恢复的 sepc/sstatus 返回 S 态原执行点。
   * 时钟或设备中断不需要像 ecall 那样将 sepc 加 4，返回后继续硬件记录的被中断位置。 */
  addi sp, sp, 256
  sret
