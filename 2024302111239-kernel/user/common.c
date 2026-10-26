/* Shell 专用 gets 钩子：字符流 read 已交付的退格在用户态撤销缓冲末尾字符。
 * 构建规则仅为 sh 包装 gets，其余程序仍使用课程用户库原入口。 */
#include "kernel/types.h"
#include "user/user.h"

char *
__wrap_gets(char *buf, int max)
{
  int i = 0;
  char c;

  while (i + 1 < max && read(0, &c, 1) == 1) {
    if (c == '\b' || c == '\x7f') {
      if (i > 0)
        i--;
      continue;
    }
    buf[i++] = c;
    if (c == '\n' || c == '\r')
      break;
  }
  buf[i] = 0;
  return buf;
}
