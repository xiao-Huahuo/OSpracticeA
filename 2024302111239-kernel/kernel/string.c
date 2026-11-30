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
