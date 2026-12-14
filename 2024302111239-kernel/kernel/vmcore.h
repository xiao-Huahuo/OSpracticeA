/* 物理页、三级页表与受控用户拷贝的公共接口；先包含 types.h、riscv.h 以取得地址和页表类型。
 * 调用方须区分“页表结构的所有权”与“被映射物理页的所有权”，失败回滚按以下约定归还。 */
#ifndef VMCORE_H
#define VMCORE_H

/* A 表示该页被硬件访问，D 表示经该映射发生写入；本内核显式开启硬件维护并打印真实位值。
 * 这些位用于观测访问状态，读写执行许可仍分别由 R/W/X/U 决定。 */
#define PTE_A (1UL << 6)
#define PTE_D (1UL << 7)
/* 叶子项的两个软件保留位：COW 代表原本可写的共享页，RSW1 记录三路及以上共享。
 * 中间页表项的同一 bit 9 仍只用于 vmmap 临时事务标记，按叶项与非叶项区分含义。 */
/* 【Lab5·PTE_COW / 软件标记】硬件只认识 PTE 的读写权限，
 * 不知道“暂时共享、写时再复制”这条内核规则。
 * fork 清除 W 并设置 COW 标志，写缺页时内核据此区分可复制的共享页与真正的只读页。 */
#define PTE_COW (1UL << 8)
#define PTE_RSW1 (1UL << 9)

/* kinit 从内核结束地址之后建立托管范围；kalloc 返回已清零且归调用方独占的一页，耗尽返回空指针。
 * kfree 只接受本分配器当前已分配的对齐页；freecount 是当前空闲数，pagecount 是扣除配额后的托管总数。 */
void kinit(uint64 start);
void *kalloc(void);
void kfree(void *page);
uint64 kfreecount(void);
uint64 kpagecount(void);

/* vmmap 成功建立整个区间，失败撤销本次叶子项与本次中间表，但叶子物理页仍归调用方处理。
 * vmwalk 只查询 L0 PTE，vmaddr 验证用户读/写许可后返回内核能访问的物理地址，失败返回 0。 */
int vmmap(pagetable_t table, uint64 va, uint64 pa, uint64 size, int flags);
pte_t *vmwalk(pagetable_t table, uint64 va);
uint64 vmaddr(pagetable_t table, uint64 va, int write);
/* vmunmap 先失效并刷新 TLB，release 决定是否释放叶子页；vmfree 仅销毁页表结构。
 * vmalloc 拥有并回滚新增用户页，vmclone 建立只读共享并跳过 guard 空洞，成功 0、失败 -1。 */
void vmunmap(pagetable_t table, uint64 va, uint64 size, int release);
void vmfree(pagetable_t table);
int vmalloc(pagetable_t table, uint64 start, uint64 end, int flags);
int vmclone(pagetable_t dst, pagetable_t src, uint64 size);
/* 处理合法 COW 写入：独占时恢复写权限，共享时复制一页；非法地址或内存耗尽返回 -1。 */
int cow_alloc(pagetable_t table, uint64 va);
/* vmcheck 检查整个用户范围，copyin 把用户数据送入内核，copyout 把内核数据写回用户。
 * copyinstr 还要求在 max 内遇到零终止符；跨页会逐页翻译，并拒绝越界、U 位缺失及权限不足。 */
int vmcheck(pagetable_t table, uint64 va, uint64 count, int write);
int copyin(pagetable_t table, void *dst, uint64 src, uint64 count);
int copyout(pagetable_t table, uint64 dst, const void *src, uint64 count);
int copyinstr(pagetable_t table, char *dst, uint64 src, uint64 max);
/* dump 按课程格式遍历当前给定页表；vmkernel 建内核根表，vmuser 建公共跳板和私有 trapframe 映射。
 * vmsatp 只编码根表的控制寄存器值，实际安装与刷新由启动或跳板路径执行。 */
void dump_pagetable(pagetable_t table);
pagetable_t vmkernel(void);
pagetable_t vmuser(uint64 trapframe);
uint64 vmsatp(pagetable_t table);
pagetable_t vmkernel_table(void);
/* 此宏只在专门的启动自测构建中启用，正式交互构建不执行耗尽分配器的压力测试。 */
#ifdef LAB3_SELFTEST
void memtest(void);
#endif

#endif
