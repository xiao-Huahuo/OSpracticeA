/* v2 赠送跳板已声明可执行节并按 4 KB 对齐；本包装仅提供页尾标号。
 * vmkernel 用 trampoline_end 核对跳板未越过一页，两个页表仍映射同一物理页。 */
#include "trampoline.S"
  .globl trampoline_end
trampoline_end:
