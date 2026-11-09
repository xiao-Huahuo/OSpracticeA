/* 启动、串口和陷阱模块共享的函数声明；头文件约定调用方式，具体实现保留在各自 C 文件。
 * 启动初始化仅由 boot hart 调用，UART 收发接口分别服务普通输出、读取进程与中断处理路径。 */
#ifndef LAB1_DEFS_H
#define LAB1_DEFS_H

/* kernel_main 进入本轮初始化与调度；consoleinit 开启接收，consoleputc 同步发一个字节。
 * consolegetc(block) 空缓冲可阻塞或返回 -1，kprintf 在统一发送接口上实现格式转换。 */
void kernel_main(void);
void consoleputc(int c);
void consoleinit(void);
int consolegetc(int block);
void kprintf(const char *format, ...);
void panic(const char *reason) __attribute__((noreturn));
/* trapinit 安装内核向量并配置外部/时钟中断，uartintr 是由设备中断分发调用的接收入口。
 * 声明中不传进程指针，当前进程与缓冲状态由各模块按自己的单 hart 协议管理。 */
void trapinit(void);
void uartintr(void);
int tick_sleep(int count);

/* 分配器同时维护每个物理页的引用数和 COW 观测值；增减、读取都经过同一把锁。 */
void kref_inc(uint64 pa);
uint64 kref_get(uint64 pa);
uint64 kshared_count(void);
uint64 kcow_copy_count(void);
void kcow_record_copy(void);
void kref_selftest(void);

#endif
