/*
 * bringup.c —— 启动胶水
 *
 * 这是 Foundation 里唯一同时碰 hdf 与 osal 的文件，属"包装位置"（01 §1.2 的特例）。
 * 有了它，apps/ 才能做到"零 hdf、零 osal、零 ifdef"。
 */

#include <stdio.h>
#include <stdarg.h>

#include "eos_subsys.h"

#include "fnd_boot.h"
#include "eos_version.h"
#include "fnd_ability.h"
#if EOS_MBR_EVENT
#include "fnd_event.h"
#endif
#if EOS_SUB_RUNTIME
#include "fnd_task.h"
#endif
#include "samgr.h"
#include "hdf_system_if.h"   /* 装配期契约（HDI）；不再引框架内部头 */
#include "kal_diag.h"        /* 启动诊断自检：抓一次返回地址链深度（KAL 诊断契约） */
#include "kal.h"

/* 板级直写串口：这里给一个弱默认实现，board/mcu/<mcu>/console.c 用强定义覆盖它。
 *   默认（native）：fputs(stdout)，输出到终端
 *   覆盖（freertos）：console.c 直写 USART，不经 stdio
 *
 * 为什么不用 _write(1, ...)：那是 newlib 的系统调用桩（freertos 版在 console.c 里），
 * **glibc 没有这个符号** —— native（S2a/S2c/S2d）三个构建全部 undefined reference。
 * fputs 两边都有：newlib 有，glibc 也有。
 * freertos 上这个 weak 定义会被 console.c 的强定义覆盖、整段丢弃，
 * 所以不会把 stdio 依赖带进固件。
 *
 * 为什么用「弱默认实现」而不是「弱引用 + NULL 检查」：
 * 后者写成 `if (sym != NULL) sym(x);` 时，GCC 10+ 的 -Wshadow 会把后半句
 * 误判成"声明一个同名函数"（VM 实测 bringup.c:38:35，构建直接失败）。 */
/* V0.9 / V9-18：版本查询（单源 VERSION → CMake 注入 EOS_VERSION_STR）。
 * 放这里而不是新开 .c：bringup.c 是 foundation 里已有的"启动胶水"，
 * 版本查询只读常量，不引入新依赖。 */
const char *eos_version(void)
{
    return EOS_VERSION_STR;
}

uint32_t eos_api_version(void)
{
    return (uint32_t)EOS_API_VERSION;
}

/* V0.9 / V9-2：常驻示例模式默认关；ESP32-S3 宿主（esp32/main/eos_main.c）强定义返回 1。 */
__attribute__((weak)) int fnd_boot_resident_requested(void)
{
    return 0;
}

__attribute__((weak)) void console_puts(const char *s)
{
    if (s == NULL) return;
    fputs(s, stdout);
}

void fnd_printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (n < 0) {
        /* 格式化本身失败：退化成原样输出格式串，至少保住"走到哪一步"这个信息 */
        console_puts(fmt);
        return;
    }
    /* vsnprintf 的返回值是"本来想写多少"；超出缓冲区时只有前 sizeof-1 字节有效 */
    if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
    buf[n] = '\0';

    console_puts(buf);
}

static uint64_t g_boot_t0_us;
static uint8_t  g_boot_marked;

void fnd_boot_time_mark(void)
{
    g_boot_t0_us = osal_time_us();
    g_boot_marked = 1u;
}

/* V0.9 三性 / V9-6：启动耗时查询（单点口径，summary 的 [boot] t_ms 与 launcher_dump 共用）。 */
uint32_t fnd_boot_elapsed_ms(void)
{
    if (!g_boot_marked) return (uint32_t)osal_time_ms();
    return (uint32_t)((osal_time_us() - g_boot_t0_us) / 1000ull);
}

int fnd_boot_core(void)
{
#if EOS_MBR_EVENT
    /* 事件线程在这里起来；服务总线是惰性初始化的，无需显式调用。
     * 裁掉 event 成员时事件子系统不存在，此段为空 —— 但函数保留，
     * 因为 lifecycle 的注册表里那一项还在（阶段顺序比实现更重要）。 */
    if (fnd_event_init() != FND_OK) return FND_E_STATE;
#endif
    /* V0.9 D-7：基础服务登记提前到 SERVICE 阶段（原只在 summary 里调），
       随后拉起 SERVICE 阶段 AUTO 服务（log 组件 on_start 真正初始化在此发生）。 */
    (void)fnd_services_register();
    (void)samgr_run_stage((uint8_t)SAMGR_STAGE_SERVICE);
    return FND_OK;
}

int fnd_boot_devices(void)
{
    /* hdf_init 会按 init_level 从 0 走到 HDF_INIT_MAX 依次 probe。
       板级设备表由 board_register() 在 FND_INIT_EARLY 注册。
       注意：hdf_init 属 HDI 装配，不属 devmgr 子系统 —— 裁掉 hardware 集
       只是不再有"按角色取设备句柄"的上层封装，设备本身仍要被枚举。 */
    int rc = hdf_init();
    if (rc == HDF_OK) {
        /* V0.9 D-7：设备枚举完成 → 拉起 DEVICE 阶段 AUTO（kv/fs/net，deps devmgr 已 READY） */
        (void)samgr_run_stage((uint8_t)SAMGR_STAGE_DEVICE);
        return FND_OK;
    }

    /* 只有 required 设备失败才会走到这里：记录失败、不降级（D-3 口径：无安全模式） */
    fnd_printf("[boot] hdf_init 返回 %d：有 required 设备缺失（记录，不降级）\n", rc);
    return FND_E_NODEV;
}

int fnd_boot_summary(void)
{
    /* V0.7：把既有基础服务登记进 SAMGR（幂等）。放在 summary 之前，
     * 让下面这行日志的"已注册数"包含它们。 */
    (void)fnd_services_register();
    /* V0.9 D-7：READY 阶段 AUTO（proto/ota/dist）在打点前拉起，计数/任务口径与旧版一致 */
    (void)samgr_run_stage((uint8_t)SAMGR_STAGE_READY);

#if EOS_SUB_RUNTIME
    uint32_t stack  = fnd_task_stack_total();
    uint32_t tasks  = fnd_task_count();
#else
    uint32_t stack  = 0u;      /* 裁剪后没有 runtime 子系统，栈统计归零 */
    uint32_t tasks  = 0u;
#endif

    fnd_printf("[boot] 服务 %u/%u  设备 %u  任务 %u  栈总量 %u B\n",
               (unsigned)samgr_count(), (unsigned)samgr_capacity(),
               (unsigned)hdf_device_count(),
               (unsigned)tasks, (unsigned)stack);

    /* 立项书 §1 的判据行：SAMGR 实际登记数 / 表容量。
     * 与上一行分开打，是因为两者的"分母"语义不同 —— 上一行的分母是服务总线
     * 容量，这一行是 SAMGR 槽位。合成一行会让"数对不上"变得无法定位。 */
    fnd_printf("[boot] SA %u/%u\n",
               (unsigned)samgr_count(), (unsigned)samgr_capacity());

    /* 栈是最容易悄悄膨胀的资源：超过一半 RAM 就该警觉（08 §8.2 C4） */
    if (stack > 24u * 1024u)
        fnd_printf("[boot] 警告：线程栈总量 %u B 偏高，检查是否有组件偷偷起线程\n",
                   (unsigned)stack);

    /* V0.6 W2/V6-4：backtrace 自检 —— 抓一次返回地址链深度，验证帧指针链在
       本目标上真的通（ARM 靠全局 -fno-omit-frame-pointer 保证）。只打深度，
       不做符号化；check_boot.py 据此断言 ≥3 层。
       V0.9 三性：EOS_KCOMP_BACKTRACE=0（裁掉 backtrace 配套件）时打印 depth=0：
       不假装有数，也不引用未编入的 osal_backtrace_capture。 */
#if !defined(EOS_KCOMP_BACKTRACE) || EOS_KCOMP_BACKTRACE
    {
        uint32_t bt[8];
        uint32_t bt_n = osal_backtrace_capture(bt, 8u);
        fnd_printf("[bt] depth=%u\n", (unsigned)bt_n);
    }
#else
    fnd_printf("[bt] depth=0\n");
#endif

    /* C6 打点（G-4）：从 main 入口（fnd_boot_time_mark）到 summary 的毫秒数。
     *   native  —— 单调时钟差（真值）
     *   freertos—— 调度器前由 DWT CYCCNT 提供（见 kal_time.c pre_sched_us）
     * 未调用 mark 时退回 osal_time_ms()（此刻在调度器前为 0，不假装有数）。 */
    fnd_printf("[boot] t_ms=%u\n", (unsigned)fnd_boot_elapsed_ms());
    return FND_OK;
}

void fnd_boot_scheduler(void)
{
    /* 调度器启动：freertos 下不返回（此后任务接管 CPU，main 不再往下走）；
       native 下立即返回（pthread 就是调度器）。 */
    osal_start();
}

void fnd_sleep_ms(uint32_t ms)
{
    if (ms == 0) return;
    (void)osal_thread_sleep_us((uint64_t)ms * 1000ull, NULL);
}
