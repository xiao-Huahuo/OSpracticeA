/* 【Lab1·kprintf】内核需要向串口打印调试信息和 Banner，但还没有用户态标准输出库。
 * 这里把格式字符串中的字符与数字转换成单个字符，最后统一交给 consoleputc 发送。 */
#include <stdarg.h>
#include "types.h"
#include "riscv.h"
#include "defs.h"

/* 【Lab1·整数输出】内核启动阶段没有现成的标准库 printf，但验收 Banner 需要把数字打印到 UART。
 * 先用“取余”取出最低位数字，再“整除”去掉这一位；由于取出顺序与阅读顺序相反，最后倒序逐字节输出，数值 0 也能打印。 */
static void
print_unsigned(uint64 value, uint base)
{
  char digits[sizeof(uint64) * 8];
  const char *alphabet = "0123456789abcdef";
  int count = 0;

  do {
    digits[count++] = alphabet[value % base];
    value /= base;
  } while (value != 0);

  while (count > 0)
    consoleputc(digits[--count]);
}

/* 【Lab1·有符号整数输出】打印错误码等负数时，不能把负号当作数字位一起处理。
 * 先写负号再打印绝对值；最小负数直接取反会溢出，因此采用安全的无符号转换方法。 */
static void
print_signed(long value)
{
  if (value < 0) {
    consoleputc('-');
    print_unsigned((uint64)(-(value + 1)) + 1, 10);
  } else {
    print_unsigned((uint64)value, 10);
  }
}

/* 【Lab1·kprintf 格式化】验收输出既有固定文字也有整数或字符串，调用者可以使用 %d、%x、%s 等格式。
 * 逐字符检查格式串，遇到格式符号就取对应参数并转换，普通字符则直接写到 UART。 */
void
kprintf(const char *format, ...)
{
  va_list args;
  va_start(args, format);

  for (const char *p = format; *p; p++) {
    int wide;

    /* 先识别普通字符与格式起始，再处理可选的 l；字符串末尾只有 % 或 %l 时直接回显并结束。
     * 这种处理在读到终止符时停止，避免继续扫描格式串之外的内存。 */
    if (*p != '%') {
      consoleputc(*p);
      continue;
    }
    p++;
    wide = (*p == 'l');
    if (wide)
      p++;
    if (*p == 0) {
      consoleputc('%');
      if (wide)
        consoleputc('l');
      break;
    }

    /* 整数转换共用进制输出，字符串遇到空指针打印 (null)，%% 输出字面百分号。
     * 未支持的转换原样回显，保持可观察行为明确，同时避免误取一个并不存在的参数。 */
    switch (*p) {
    case 'c':
      consoleputc(va_arg(args, int));
      break;
    case 's': {
      const char *text = va_arg(args, const char *);
      if (text == 0)
        text = "(null)";
      while (*text)
        consoleputc(*text++);
      break;
    }
    case 'd':
      print_signed(wide ? va_arg(args, long) : va_arg(args, int));
      break;
    case 'u':
      print_unsigned(wide ? va_arg(args, unsigned long) : va_arg(args, uint), 10);
      break;
    case 'x':
      print_unsigned(wide ? va_arg(args, unsigned long) : va_arg(args, uint), 16);
      break;
    case '%':
      consoleputc('%');
      break;
    default:
      consoleputc('%');
      if (wide)
        consoleputc('l');
      consoleputc(*p);
      break;
    }
  }
  /* 结束可变参数遍历，与 va_start 配对；缓冲与状态均位于当前调用栈，无跨调用的格式化缓存。 */
  va_end(args);
}

/* 锁、状态机或页表不变量破坏后保留诊断文本并停机；普通用户错误由系统调用返回 -1。 */
void
panic(const char *reason)
{
  intr_off();
  kprintf("panic: %s\n", reason);
  for (;;)
    asm volatile("wfi");
}
