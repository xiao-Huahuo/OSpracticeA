/* 内核最小格式化输出：逐字符解析格式串，最终统一经 consoleputc 发送到 UART。
 * 内核为 freestanding 环境，因此实现所需格式转换，不依赖宿主机 printf 或动态内存。 */
#include <stdarg.h>
#include "types.h"
#include "riscv.h"
#include "defs.h"

/* 用“取余得到末位、整除去掉末位”把整数转为指定进制，所得字符顺序与显示顺序相反。
 * 先压入局部数组再倒序输出；do/while 使数值 0 也至少打印一个数字，小写字母用于十六进制。 */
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

/* 负数先输出负号，再转换其绝对值；最小有符号数的正值超出同类型上限，直接 -value 会溢出。
 * 这里先对 value+1 取负，再在无符号域加回 1，使最小整数也能正确输出。 */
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

/* 按格式串消费可变参数：普通字符直接输出，% 引出转换，l 表示读取 long 宽度。
 * va_arg 的取值类型必须匹配调用方传入类型；字符参数按 C 默认提升规则以 int 读取。 */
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
