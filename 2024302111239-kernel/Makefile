# 个人累积内核构建入口；Lab 2 用户程序规则由 Makefile.upgrade 提供。
CC   = riscv64-unknown-elf-gcc
LD   = riscv64-unknown-elf-ld
CFLAGS = -Wall -Werror -O -std=gnu99 -mcmodel=medany -ffreestanding \
         -nostdlib -fno-common -ggdb -march=rv64gc -fno-stack-protector -fno-pie
QEMU = qemu-system-riscv64

OBJS = kernel/entry.o kernel/start.o kernel/console.o kernel/printf.o kernel/main.o \
       kernel/kalloc.o kernel/vm.o kernel/proc.o kernel/swtch.o \
       kernel/trap.o kernel/kernelvec.o kernel/syscall.o kernel/spinlock.o \
       kernel/trampoline_wrap.o kernel/string.o kernel/sleeplock.o kernel/bio.o \
       kernel/log.o kernel/fs.o kernel/file.o kernel/sysfile.o kernel/crash.o kernel/virtio_disk.o

kernel/kernel: $(OBJS) kernel/kernel.ld
	$(LD) -T kernel/kernel.ld -o $@ $(OBJS)

%.o: %.c kernel/riscv.h kernel/course_sid.h kernel/defs.h kernel/vmcore.h kernel/spinlock.h \
       kernel/proc.h kernel/param.h kernel/memlayout.h kernel/types.h
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

%.o: %.S kernel/course_sid.h
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

kernel/trampoline_wrap.o: kernel/trampoline.S

# 验收环境固定(排雷环节禁止改动本行以下内容)
# 【Lab1·QEMU 启动】执行 make qemu 时，先构建内核镜像，再让 QEMU 从 virt 机器的启动环境加载 kernel/kernel，并通过终端串口观察内核输出。
qemu: kernel/kernel
	$(QEMU) -machine virt -bios none -kernel kernel/kernel -nographic

clean:
	rm -f kernel/*.o kernel/kernel

include Makefile.upgrade

# 课程 sh.c 与 ulib.c 保持原字节，个人 common.c 只为 Shell 提供退格钩子。
user-flat/sh.bin: override LD += --wrap=gets
user-flat/sh.bin: user/common.c

UPROGS += badecall bufstorm inputcheck badptr badaccess memcap vmcheck bgspin
# Lab 4 三个课程测试进入现有内嵌程序表；个人 Shell 的 common.c 保持退格钩子职责。
UPROGS += bench lottery_test stride_test
# 学号策略 ID 9 的两段观测用例也内嵌进内核，供现场从 sh 直接执行。
UPROGS += priority9
# Lab 5 课程赠送的三个测试程序进入同一内嵌程序表。
UPROGS += zerocopy cowpair echo
# 自编综合测试覆盖 COW 引用、参数边界、配额和终止。
UPROGS += cowtest
# 课程文件系统测试以 ELF 格式写入磁盘镜像，保留已有用户程序集合。
UPROGS += fsstress cat crashtest fstest
kernel/userimg.S: user-flat/badecall.bin user-flat/bufstorm.bin \
                  user-flat/inputcheck.bin user-flat/badptr.bin

clean: clean-extra

# Lab 3 从赠送链接脚本派生页边界，保留 user.ld 与原规则内容。
USER_BINS = $(addprefix user-flat/,$(UPROGS:=.bin))
$(USER_BINS): user-flat/%.bin: user/%.c user/user.h user/ulib.c user/printf.c \
                             user/usys.S user/common.c user/user.ld build_user.py \
                             kernel/types.h kernel/riscv.h kernel/memlayout.h \
                             kernel/course_sid.h kernel/param.h kernel/syscall.h \
                             kernel/vm.h kernel/stat.h kernel/fcntl.h
	python3 build_user.py --cc "$(CC)" --ld "$(LD)" --objcopy "$(OBJCOPY)" \
	  --flags="$(UFLAGS)" $*

user-flat/badaccess.bin: tests/badaccess.c
user-flat/memcap.bin: tests/memcap.c
user-flat/badecall.bin: tests/badecall.c
user-flat/bufstorm.bin: tests/bufstorm.c
# 课程测试公共源码另存为 lab4_common.c，避免覆盖个人 user/common.c。
user-flat/bench.bin user-flat/lottery_test.bin user-flat/stride_test.bin user-flat/priority9.bin: user/lab4_common.c user/common.h
kernel/userimg.S: $(USER_BINS)
kernel/userlayout.S: $(USER_BINS) build_user.py
	python3 build_user.py --layout $(UPROGS)

ifdef LAB3_SELFTEST
CFLAGS += -DLAB3_SELFTEST
OBJS += kernel/memtest.o
kernel/kernel: kernel/memtest.o
endif

ifdef LAB6_SELFTEST
CFLAGS += -DLAB6_SELFTEST
endif

clean: clean-lab3
clean-lab3:
	rm -f kernel/userlayout.S

# 磁盘镜像与内核共享课程参数，QEMU 挂载 VirtIO 设备供内核访问。
HOSTCC ?= cc
QEMUOPTS_FS = -global virtio-mmio.force-legacy=false \
              -drive file=fs.img,if=none,format=raw,id=x0 \
              -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
override QEMU += $(QEMUOPTS_FS)
.PRECIOUS: user-flat/%.bin

user/_%: user-flat/%.bin
	$(OBJCOPY) -S user-flat/$*.elf $@

mkfs/mkfs: mkfs/mkfs.c kernel/fs.h kernel/param.h kernel/types.h kernel/stat.h kernel/course_sid.h
	$(HOSTCC) -Wall -Werror -I. -o $@ mkfs/mkfs.c

fs.img: mkfs/mkfs $(patsubst %,user/_%,$(UPROGS))
	./mkfs/mkfs $@ $(patsubst %,user/_%,$(UPROGS))

fsimg: fs.img
qemu: fs.img
kernel/kernel: fs.img

clean: clean-lab6
clean-lab6:
	rm -f user/_* mkfs/mkfs fs.img
