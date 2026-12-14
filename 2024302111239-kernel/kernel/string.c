/* 内核使用的字节操作，运行于无宿主机 C 库的 S 态。
 * memmove 支持源区与目标区重叠，长度由调用方在各自的对象边界内检查。 */
#include "types.h"
#include "defs.h"

void *
memset(void *dst, int value, uint count)
{
  uchar *p = dst;
  for (uint i = 0; i < count; i++)
    p[i] = (uchar)value;
  return dst;
}

/* 【Lab3·memmove】当内核已经有合法的可访问地址时，
 * 只需要逐字节搬数据，不必再查询某个用户进程的页表。
 * 这里处理普通内存复制及源、目标重叠问题；用户地址必须先经 copyin/copyout 检查和转换。 */
void *
memmove(void *dst, const void *src, uint count)
{
  uchar *d = dst;
  const uchar *s = src;
  if ((uint64)d < (uint64)s) {
    for (uint i = 0; i < count; i++)
      d[i] = s[i];
  } else if ((uint64)d > (uint64)s) {
    while (count > 0) {
      count--;
      d[count] = s[count];
    }
  }
  return dst;
}
