/* 控制台驱动：轮询 UART 发送，接收中断把字符写入环形缓冲，进程上下文负责读取。
 * 本轮单 hart 且中断路径不分配内存；屏蔽本核中断保护缓冲索引及睡眠交接。 */
#include "types.h"
#include "riscv.h"
#include "memlayout.h"
#include "course_sid.h"
#include "defs.h"
#include "vmcore.h"
#include "proc.h"

/* 本实现对应当前学号的明文 Banner 协议，参数由 course_sid.h 唯一提供。
 * 编译期核对协议，避免参数改变后继续输出另一种协议格式。 */
#if LAB1_BANNER_PROTOCOL != 0
#error This personal Lab 1 console requires the assigned plain-line protocol
#endif

/* UART 通过内存映射寄存器收发字节，偏移以字节计；LSR 的 THRE 表示可发送，DR 表示有可读数据。
 * volatile 要求每次访问都实际触及硬件，避免编译器把不断变化的寄存器当成普通缓存变量。 */
#define UART_THR 0
#define UART_RHR 0
#define UART_IER 1
#define UART_FCR 2
#define UART_LSR 5
#define UART_LSR_THRE (1 << 5)
#define UART_LSR_DR 1
#define THROTTLE_BYTES (16 + COURSE_SID % 16)
#define THROTTLE_NOPS 32

/* read/write 索引单调递增，差值表示未读数量，对容量取模才得到数组下标。
 * input_line_chars 只跟踪已回显的当前行，用于判断退格是否能删字，与缓冲占用量含义不同。 */
static uint64 sent_bytes;
static struct spinlock input_lock;
static char input[LAB2_BUF_SIZE];
static uint64 input_read, input_write;

static uint64 input_line_chars;

/* 开启 UART FIFO 与接收中断；PLIC 和 CPU 的中断开关由 trapinit 负责，接收链路需共同生效。
 * 初始化只设置设备，实际字节搬运等 UART 中断到来后由 uartintr 完成。 */
void
consoleinit(void)
{
  volatile uint8 *uart = (volatile uint8 *)UART0;
  initlock(&input_lock, "input");
  uart[UART_FCR] = 1;
  uart[UART_IER] = 1;
}

/* 同步输出一个字节：等 THRE 置位再写发送寄存器，按学号节流，保证 Banner 的字节顺序。
 * 记住调用前的中断状态，发送后只恢复原先已开启的中断，兼容启动和中断上下文。 */
void
consoleputc(int c)
{
  volatile uint8 *uart = (volatile uint8 *)UART0;
  int enabled = intr_get();

  intr_off();

  /* 等待硬件报告发送保持寄存器空闲；写 THR 提交本字节，而不是直接修改屏幕内容。
   * 串口设备随后把该字节交给 QEMU，宿主机终端才显示字符。 */
  while ((uart[UART_LSR] & UART_LSR_THRE) == 0)
    ;
  uart[UART_THR] = (uint8)c;

  /* 每发送规定数量的字节执行短暂 nop 节流；阈值由 COURSE_SID 派生，属于 Lab 1 的个性化要求。
   * 该计数针对实际发送字节，普通字符、换行和退格回显序列都会计入。 */
  sent_bytes++;
  if (sent_bytes % THROTTLE_BYTES == 0) {
    for (int i = 0; i < THROTTLE_NOPS; i++)
      asm volatile("nop");
  }
  if (enabled)
    intr_on();
}

/* 中断生产者：读取硬件中所有已到达字节，完成控制键、回车统一、入队和回显，再按语义唤醒读者。
 * 缓冲满时丢弃新字节以保护数组边界；仅对成功接收的字符更新索引与当前行状态。 */
void
uartintr(void)
{
  volatile uint8 *uart = (volatile uint8 *)UART0;

  while (uart[UART_LSR] & UART_LSR_DR) {
    int c = uart[UART_RHR];
    int erase;
    acquire(&input_lock);
    /* Control+P 只登记页表重放请求并唤醒读者，耗时的遍历和打印交给进程上下文。
     * 该控制键不进入输入队列，因此不会成为 Shell 命令的一部分。 */
    if (c == 0x10) {
      proc_dump_request();
      proc_wakeup(input);
      release(&input_lock);
      continue;
    }
    /* 把终端回车统一为换行，识别两种退格字节；空行退格及满缓冲都在入队前拒绝。
     * 用 write-read 判断满，避免数组下标取模后把“空”与“满”混淆。 */
    if (c == '\r')
      c = '\n';
    erase = c == '\b' || c == '\x7f';
    if (erase && input_line_chars == 0) {
      release(&input_lock);
      continue;
    }
    if (input_write - input_read == LAB2_BUF_SIZE) {
      release(&input_lock);
      continue;
    }
    /* 入队后再回显：退格输出退格/空格/退格，普通字符直接发送，换行重置当前行字符数。
     * 字符流模式每字节唤醒；行缓冲模式等换行才唤醒，实际读取长度仍由 sys_read 决定。 */
    input[input_write++ % LAB2_BUF_SIZE] = c;
    if (erase) {
      input_line_chars--;
      consoleputc('\b');
      consoleputc(' ');
      consoleputc('\b');
    } else {
      consoleputc(c);
      input_line_chars = c == '\n' ? 0 : input_line_chars + 1;
    }
    if (LAB2_BUF_SEMANTICS == 1 || c == '\n')
      proc_wakeup(input);
    release(&input_lock);
  }
}

/* 读取进程在 input_lock 下检查和取字节；空缓冲时让 sleep 原子地从此锁交接到进程锁。
 * 醒来继续循环检查，Control+P 也可唤醒读者做页表重放而不消耗输入字符。 */
int
consolegetc(int block)
{
  int c;

  for (;;) {
    /* 长输出在无锁的进程上下文执行；缓冲条件仍由 input_lock 独占检查。
     * sleep 返回时重新取得条件锁，调用方才可继续观察新字节。 */
    proc_dump_poll();
    acquire(&input_lock);
    if (input_read != input_write)
      break;
    if (!block || proc_killed(myproc())) {
      release(&input_lock);
      return -1;
    }
    proc_sleep(input, &input_lock);
    release(&input_lock);
  }
  c = input[input_read++ % LAB2_BUF_SIZE];
  release(&input_lock);
  return c;
}

/* 保留 Lab 2 字符流与退格语义，文件层已检查描述符和整个用户缓冲范围。 */
int
consoleread(uint64 dst, int count)
{
  struct proc *p = myproc();
  int used = 0;
  while (used < count) {
    int c = consolegetc(1);
    if (c < 0)
      break;
    if (count > 1 && (c == '\b' || c == '\x7f')) {
      if (used > 0)
        used--;
      continue;
    }
    char ch = c;
    if (copyout(p->pagetable, dst + used, &ch, 1) < 0)
      return -1;
    used++;
    if (ch == '\n')
      break;
  }
  return used;
}

/* 分小块读取用户内存再输出 UART，避免假定用户虚拟地址可以由内核直接访问。 */
int
consolewrite(uint64 src, int count)
{
  char buffer[128];
  for (int used = 0; used < count;) {
    int n = count - used;
    if (n > sizeof(buffer))
      n = sizeof(buffer);
    if (copyin(myproc()->pagetable, buffer, src + used, n) < 0)
      return -1;
    for (int i = 0; i < n; i++)
      consoleputc(buffer[i]);
    used += n;
  }
  return count;
}
