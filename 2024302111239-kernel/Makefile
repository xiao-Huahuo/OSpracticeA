# 个人累积内核构建入口；Lab 2 用户程序规则由 Makefile.upgrade 提供。
CC   = riscv64-unknown-elf-gcc
LD   = riscv64-unknown-elf-ld
CFLAGS = -Wall -Werror -O -std=gnu99 -mcmodel=medany -ffreestanding \
         -nostdlib -fno-common -ggdb -march=rv64gc -fno-stack-protector -fno-pie
QEMU = qemu-system-riscv64

OBJS = kernel/entry.o kernel/start.o kernel/console.o kernel/printf.o kernel/main.o \
       kernel/kalloc.o kernel/vm.o kernel/proc.o kernel/swtch.o \
       kernel/trap.o kernel/kernelvec.o kernel/syscall.o \
       kernel/trampoline_wrap.o kernel/userimg.o kernel/userlayout.o

kernel/kernel: $(OBJS) kernel/kernel.ld
	$(LD) -T kernel/kernel.ld -o $@ $(OBJS)

%.o: %.c kernel/riscv.h kernel/course_sid.h kernel/defs.h kernel/vmcore.h \
       kernel/proc.h kernel/param.h kernel/memlayout.h kernel/types.h
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

%.o: %.S kernel/course_sid.h
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

kernel/trampoline_wrap.o: kernel/trampoline.S

# 验收环境固定(排雷环节禁止改动本行以下内容)
qemu: kernel/kernel
	$(QEMU) -machine virt -bios none -kernel kernel/kernel -nographic

clean:
	rm -f kernel/*.o kernel/kernel

include Makefile.upgrade

# Keep the gifted sh.c and ulib.c unchanged; use the optional user/common.c hook.
user-flat/sh.bin: override LD += --wrap=gets
user-flat/sh.bin: user/common.c

UPROGS += badecall bufstorm inputcheck badptr badaccess memcap vmcheck bgspin
kernel/userimg.S: user-flat/badecall.bin user-flat/bufstorm.bin \
                  user-flat/inputcheck.bin user-flat/badptr.bin

clean: clean-extra

# Lab 3 derives the page boundary without modifying the gifted user.ld/rules.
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
kernel/userimg.S: $(USER_BINS)
kernel/userlayout.S: $(USER_BINS) build_user.py
	python3 build_user.py --layout $(UPROGS)

ifdef LAB3_SELFTEST
CFLAGS += -DLAB3_SELFTEST
OBJS += kernel/memtest.o
kernel/kernel: kernel/memtest.o
endif

clean: clean-lab3
clean-lab3:
	rm -f kernel/userlayout.S
