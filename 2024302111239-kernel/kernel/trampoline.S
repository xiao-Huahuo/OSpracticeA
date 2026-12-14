        #
        # 【Lab2·Trampoline】用户态发生系统调用或异常时，CPU 已进入 S 态，但仍暂用用户页表；需要跳板保存现场并切换执行环境。
        # the kernel, and returns from kernel to user.
        #
        # 【为什么映射同一位置】切换 satp 的前后都要继续执行同一段指令，因此内核页表和用户页表必须在同一虚拟地址映射 Trampoline。
        # at the same virtual address (TRAMPOLINE)
        # in user and kernel space so that it continues
        # to work when it switches page tables.
        # kernel.ld causes this code to start at 
        # a page boundary.
        #

#include "riscv.h"
#include "memlayout.h"

# [lab3 增量包 v2 修复覆盖] 段声明由 .section trampsec 改为携带 "ax"(可分配
# 可执行)属性,并在段首增加 .align 12(4KB 对齐)。原声明生成的段无
# SHF_ALLOC/SHF_EXECINSTR 标志:链接后不进入任何可加载段(符号地址为 0),
# lab3 启用 uservec/userret 时首次陷入将跳转 0 地址。参考库 xv6 依靠其
# kernel.ld 的 *(trampsec) 收集规则规避,本课程预置 kernel.ld 无该规则,
# 【Lab2/3·uservec 入口】因为用户陷入内核时仍使用用户页表，跳板必须在用户/内核两套页表的同一虚拟地址可执行，才能安全保存现场和切换 satp。
.section trampsec, "ax"
.align 12
.globl trampoline
.globl usertrap
trampoline:
.align 4
.globl uservec
uservec:    
	#
        # trap.c sets stvec to point here, so
        # 【uservec 的入口时机】CPU 从 U 态陷入时，按照 stvec 跳到这里；此刻还不能直接使用普通内核栈与页表。
        # in supervisor mode, but with a
        # user page table.
        #

        # 【保存 a0】下面需要借用 a0 作 Trapframe 地址，因此先把用户原本的 a0 暂存 sscratch，稍后再补存回 Trapframe。
        # a0 can be used to get at TRAPFRAME.
        csrw sscratch, a0

        # 【每进程独立现场】不同进程的 Trapframe 物理页不同，但在各自用户页表里都映射到相同的 TRAPFRAME 虚拟地址。
        # but it's mapped to the same virtual address
        # (TRAPFRAME) in every process's user page table.
        li a0, TRAPFRAME
        
        # 【uservec 保存现场】把用户通用寄存器写进当前进程 Trapframe，这样系统调用或调度完成后可以无损恢复用户程序。
        sd ra, 40(a0)
        sd sp, 48(a0)
        sd gp, 56(a0)
        sd tp, 64(a0)
        sd t0, 72(a0)
        sd t1, 80(a0)
        sd t2, 88(a0)
        sd s0, 96(a0)
        sd s1, 104(a0)
        sd a1, 120(a0)
        sd a2, 128(a0)
        sd a3, 136(a0)
        sd a4, 144(a0)
        sd a5, 152(a0)
        sd a6, 160(a0)
        sd a7, 168(a0)
        sd s2, 176(a0)
        sd s3, 184(a0)
        sd s4, 192(a0)
        sd s5, 200(a0)
        sd s6, 208(a0)
        sd s7, 216(a0)
        sd s8, 224(a0)
        sd s9, 232(a0)
        sd s10, 240(a0)
        sd s11, 248(a0)
        sd t3, 256(a0)
        sd t4, 264(a0)
        sd t5, 272(a0)
        sd t6, 280(a0)

	# save the user a0 in p->trapframe->a0
        csrr t0, sscratch
        sd t0, 112(a0)

        # 【切换到进程内核栈】用户态 sp 不能直接用来运行内核，先从 Trapframe 取出该进程的 kernel_sp。
        ld sp, 8(a0)

        # make tp hold the current hartid, from p->trapframe->kernel_hartid
        ld tp, 32(a0)

        # 【进入 C 语言陷入处理】现场和执行环境准备妥当后，读取预存的 usertrap 地址，转入内核代码判断 scause。
        ld t0, 16(a0)

        # 【准备切换页表】陷入时仍沿用用户 satp，先从 Trapframe 取内核页表地址，然后才能写 satp。
        ld t1, 0(a0)

        # wait for any previous memory operations to complete, so that
        # they use the user page table.
        sfence.vma zero, zero

        # 【切换 satp】保存完用户现场后改用全局内核页表，让接下来的 usertrap 能访问内核内存与设备。
        csrw satp, t1

        # 【同步 TLB】satp 改变后刷新地址翻译缓存，避免继续用旧地址空间的翻译结果。
        sfence.vma zero, zero

        # 【交给 usertrap】uservec 只负责保存现场和切换环境；用户为何陷入要由 usertrap 检查 scause 决定。
        jalr t0

.globl userret
userret:
        # 【userret / 返回用户态】陷入处理完成后走回跳板：切换回用户页表、恢复 Trapframe 的寄存器，再执行 sret。
        # return from kernel to user.

        # flush icache, in case this is the first time
        # we're running this proc on this hart.
        fence.i

        # 【返回用户地址空间】先将 satp 切回目标进程的用户页表，随后才能用相同的 TRAPFRAME 地址恢复该进程现场。
        sfence.vma zero, zero
        csrw satp, a0
        sfence.vma zero, zero

        li a0, TRAPFRAME

        # 【恢复用户现场】从 Trapframe 逐个取回用户寄存器；a0 最后恢复，因为它此前被用作 Trapframe 指针。
        ld ra, 40(a0)
        ld sp, 48(a0)
        ld gp, 56(a0)
        ld tp, 64(a0)
        ld t0, 72(a0)
        ld t1, 80(a0)
        ld t2, 88(a0)
        ld s0, 96(a0)
        ld s1, 104(a0)
        ld a1, 120(a0)
        ld a2, 128(a0)
        ld a3, 136(a0)
        ld a4, 144(a0)
        ld a5, 152(a0)
        ld a6, 160(a0)
        ld a7, 168(a0)
        ld s2, 176(a0)
        ld s3, 184(a0)
        ld s4, 192(a0)
        ld s5, 200(a0)
        ld s6, 208(a0)
        ld s7, 216(a0)
        ld s8, 224(a0)
        ld s9, 232(a0)
        ld s10, 240(a0)
        ld s11, 248(a0)
        ld t3, 256(a0)
        ld t4, 264(a0)
        ld t5, 272(a0)
        ld t6, 280(a0)

	# restore user a0
        ld a0, 112(a0)
        
        # 【sret】用户寄存器恢复后，sret 按 sstatus 切回 U 态，并从 sepc 指定的用户 PC 继续执行。
        # prepare_return() sets up sstatus and sepc.
        sret
