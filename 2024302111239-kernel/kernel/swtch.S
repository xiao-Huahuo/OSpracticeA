/* 内核上下文切换：a0 指向待保存的旧 context，a1 指向即将恢复的新 context。
 * 只处理调用约定要求的 ra、sp、s0～s11；进程状态、用户现场和页表由 C 调度与陷入模块管理。 */
  .section .text
  .globl swtch
swtch:
  /* 保存旧执行流的返回地址和栈指针，再保存 12 个被调用者保存寄存器。
   * 之后再次恢复这个 context 时，ret 会回到本次 swtch 调用之后，继续原函数未完成的工作。 */
  sd ra, 0(a0)
  sd sp, 8(a0)
  sd s0, 16(a0)
  sd s1, 24(a0)
  sd s2, 32(a0)
  sd s3, 40(a0)
  sd s4, 48(a0)
  sd s5, 56(a0)
  sd s6, 64(a0)
  sd s7, 72(a0)
  sd s8, 80(a0)
  sd s9, 88(a0)
  sd s10, 96(a0)
  sd s11, 104(a0)

  /* 按完全相同的偏移取出新 context：sp 换成新执行流的内核栈，ra 换成它应恢复的位置。
   * 因此 ret 看起来是函数返回，实际已经转入另一执行流；新进程第一次恢复时 ra 被设为 forkret。 */
  ld ra, 0(a1)
  ld sp, 8(a1)
  ld s0, 16(a1)
  ld s1, 24(a1)
  ld s2, 32(a1)
  ld s3, 40(a1)
  ld s4, 48(a1)
  ld s5, 56(a1)
  ld s6, 64(a1)
  ld s7, 72(a1)
  ld s8, 80(a1)
  ld s9, 88(a1)
  ld s10, 96(a1)
  ld s11, 104(a1)
  /* ret 使用刚恢复的 ra 跳转，本函数不执行 sret，也不直接进入用户态；用户态返回由跳板另行完成。 */
  ret
