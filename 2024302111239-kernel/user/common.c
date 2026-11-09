/* Shell 专用 gets 钩子：退格撤销当前字符，行结束符只作为输入边界而不放进参数。
 * 构建规则仅为 sh 包装 gets，其余程序仍使用课程用户库原入口；课程 Shell 保持原字节。 */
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
    if (c == '\n' || c == '\r')
      break;
    buf[i++] = c;
  }
  buf[i] = 0;
  return buf;
}
