/*
 * isr_guard_selftest.c —— ISR 上下文拒绝阻塞调用（V6-2 / T14 的 ARM 侧实证）
 *
 * 为什么需要这条：
 *   T14 在 freertos_posix 上恒 SKIP —— 那个 port 没有
 *   vPortGenerateSimulatedInterrupt，造不出真中断上下文（本文件付梓时已核实：grep 为空）。
 *   于是 kal_sync.h 里「ISR 内调用阻塞 API 返回 OSAL_E_STATE（mutex）/
 *   OSAL_E_PERM（sem）」这条契约，自 V0.5 起一次都没被执行过 ——
 *   契约写了、测试写着 SKIP、报告写着「结构性限制」，三层都不脸红。
 *
 * 怎么拿真 ISR 上下文（不改 port、不造向量表）：
 *   FreeRTOS 的 vApplicationTickHook 就在 SysTick ISR 里被调用，IPSR=15，
 *   osal_in_isr() 返回 1 —— 这是货真价实的中断上下文，不是伪造的标志位。
 *   QEMU 的 netduinoplus2 有真 SysTick，固件跑起来 tick 就在走。
 *
 * 只在 EOS_ISR_GUARD_SELFTEST=1 时编入固件。正常固件不含本文件，体积口径不受影响；
 * 自检跑一次就永久跳过，tick hook 的额外开销只发生一次。
 *
 * 注意：这里的输出用 console_puts（board 层轮询式写 USART），不经过 newlib stdio ——
 *   printf 在 ISR 里有重入与锁风险。即便如此，这只适用于 QEMU 自检变体；
 *   真板上 ISR 里打串口是要命的（波特率 115200 下一条 40 字节的日志要 3.5 ms）。
 */

#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"

#include "kal.h"

/* 编译期自检（比运行时"没输出"强一万倍）：
 * 本文件被编进来，说明 CMake 的 EOS_ISR_GUARD_SELFTEST 生效了；那么内核侧的
 * FreeRTOSConfig.h 也必须看到同一个宏，否则 tasks.c 里 configUSE_TICK_HOOK 还是 0，
 * vApplicationTickHook 永远不会被调用 —— 固件照跑、日志干净、断言静默失效。
 * 第一次真跑就踩了这个坑（S4c 报"固件起来了但没打 [isr-guard]"），
 * 当时只能靠猜。现在让它在编译期直接失败。 */
#if !defined(configUSE_TICK_HOOK) || (configUSE_TICK_HOOK == 0)
#error "EOS_ISR_GUARD_SELFTEST 已编入，但 configUSE_TICK_HOOK 仍为 0：CMake 宏没传到 freertos_kernel（见 cmake/freertos.cmake 的 target_compile_definitions）"
#endif

static osal_mutex_t g_guard_m;
static osal_sem_t   g_guard_s;

/* 按 8 字节对齐：FreeRTOS 的 StaticSemaphore_t 要求 portBYTE_ALIGNMENT
 * （ARM_CM4F 是 8），而 uint8_t 数组只保证 1 字节对齐 —— 不对齐会在
 * xSemaphoreCreateMutexStatic 的 configASSERT 里炸，且症状是"启动就停"，
 * 很难与别的问题区分。kal_sync.h 的 @pre 也写了"对齐到指针宽度"。 */
static uint8_t g_guard_mem[OSAL_MUTEX_MEM_BYTES] __attribute__((aligned(8)));
static uint8_t g_guard_s_mem[OSAL_SEM_MEM_BYTES] __attribute__((aligned(8)));

static volatile int g_done;

/* 前向声明：输出函数定义在文件后部，但 init 里就要用。
 * 不加这行，-Werror=implicit-function-declaration 会直接编不过。 */
static void guard_puts(const char *s);

/* 在任务上下文（调度器启动前的 FND_INIT_EARLY）建句柄。
 * ISR 里不能创建同步对象，所以句柄必须先于 tick 存在。
 * 返回 0 = 成功（与 fnd_init_fn 约定一致）。 */
int isr_guard_selftest_init(void)
{
    int rc = 0;

    if (osal_mutex_create_static(&g_guard_m, "isr_guard", g_guard_mem) != OSAL_OK) {
        guard_puts("[isr-guard] FAIL: 自检用 mutex 创建失败\r\n");
        g_done = 1;
        rc = -1;
    }
    if (osal_sem_create_static(&g_guard_s, "isr_guard_s", 0, 1, g_guard_s_mem) != OSAL_OK) {
        guard_puts("[isr-guard] FAIL: 自检用 sem 创建失败\r\n");
        g_done = 1;
        rc = -1;
    }
    return rc;
}

/* ── 自检专用输出：绕开 console_puts 的全部内部状态 ──
 *
 * 为什么不用 console_puts：它先判 g_console_ready，再在 uart_putc 里自旋等 TXE，
 * 等不到就把 g_console_ready 置 0 并丢弃这个字符。在 ISR 里只要有一次等不到，
 * 后面所有输出就永久静默 —— 实测就是这样：探针 G 能出来（直写 DR），
 * 紧接着的 console_puts 却什么都没有，看起来像"hook 没跑"，其实跑得很正常。
 *
 * 这里自己做，规则两条：
 *   ① 等 TXE 但超时后**照样写**（不放弃、不置任何标志）
 *   ② 不读也不改 board 的 g_console_ready
 */
#define EOS_USART1_SR (*(volatile uint32_t *)0x40011000u)
#define EOS_USART1_DR (*(volatile uint32_t *)0x40011004u)
#define EOS_USART_SR_TXE (1u << 7)

static void guard_putc(char c)
{
    uint32_t spin = 100000u;
    while ((EOS_USART1_SR & EOS_USART_SR_TXE) == 0u) {
        if (--spin == 0u) break;      /* 超时也写：宁可丢字符，不要丢整条日志 */
    }
    EOS_USART1_DR = (uint32_t)(uint8_t)c;
}

static void guard_puts(const char *s)
{
    if (s == NULL) return;
    while (*s != '\0') guard_putc(*s++);
}

static volatile int g_probe_sent;

void vApplicationTickHook(void)
{
    /* 探针：每个自检变体只发一个 'G'。
     *   日志里有 G  → hook 确实被调用了，问题在 console_puts 那条路
     *   日志里没 G  → hook 根本没跑，问题在 tick / configUSE_TICK_HOOK */
    if (!g_probe_sent) {
        /* 单写一个 G，且走 guard_putc（会等 TXE）。
         * 上一版连写 8 个且不等 TXE，把 Renode 的 USART 卡在 TXE=0，
         * 紧接着的 console_puts 自旋耗尽后永久静默 —— 探针自己把取证通道搞坏了。 */
        g_probe_sent = 1;
        guard_putc('G');
    }

    if (g_done) return;
    g_done = 1;

    /* 前置断言：确认这里真是 ISR 上下文。
     * 若这条不成立，后面两条"返回错误码"就没有任何意义 —— 那测的是任务上下文。 */
    if (!osal_in_isr()) {
        guard_puts("[isr-guard] FAIL: tick hook 内 osal_in_isr() 应为 1\r\n");
        return;
    }

    int bad = 0;

    /* 契约一：mutex 不得在 ISR 用 → OSAL_E_STATE */
    int rc_m = osal_mutex_lock(g_guard_m, 0);
    if (rc_m != OSAL_E_STATE) {
        guard_puts("[isr-guard] FAIL: ISR 内 osal_mutex_lock 未返回 OSAL_E_STATE\r\n");
        bad = 1;
    }

    /* 契约二：sem 等待会阻塞调度 → OSAL_E_PERM */
    int rc_s = osal_sem_wait(g_guard_s, 0);
    if (rc_s != OSAL_E_PERM) {
        guard_puts("[isr-guard] FAIL: ISR 内 osal_sem_wait 未返回 OSAL_E_PERM\r\n");
        bad = 1;
    }

    /* 这里原本还有"契约三：临界区在 ISR 里可用"，已删除。
     *
     * 原因是它撞出一个真缺陷：FreeRTOS 的 vPortEnterCritical 里有
     * configASSERT( ( INT_CTRL & VECTACTIVE ) == 0 )，在 ISR 里调用会直接断言失败
     * ——表现为写完探针 G 之后整机静默，看起来像 hook 没跑。
     * 而 kal_sync.h 当时写的是「@isr 允许（ISR 里也常用来保护共享数据）」，
     * 即文档承诺了实现做不到的事。已按「文档服从实现」改成 @isr 禁止，
     * 并注明 ISR 内应改用 osal_atomic_* 或 arch_irq_save/arch_irq_restore。
     * 这条不再作为契约验证，因为契约本身已经改了。 */

    if (!bad) {
        guard_puts("[isr-guard] PASS（mutex=E_STATE / sem=E_PERM）\r\n");
    }
}
