# 【Lab4·swtch / Context】进程在内核里让出 CPU 后，要保存当前内核执行位置，下一次才能接着上次的调用继续。
#
#   void swtch(struct context *old, struct context *new);
# 
# 【切换顺序】a0 指向旧 Context，a1 指向新 Context；先保存 ra/sp/s0～s11，再加载新 Context，ret 就从新栈的返回位置运行。


.globl swtch
swtch:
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
# 【Lab4·恢复 Context】因为 CPU 接下来要运行另一个进程，先保存旧内核寄存器，再从新 Context 恢复 ra、sp 和 s0～s11，ret 就进入新执行流。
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
        
        ret

	
