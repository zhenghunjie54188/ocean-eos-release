/*
 * app_main.c —— demo 应用入口
 *
 * 这个文件是"应用层该长什么样"的样板，因此它必须满足：
 *   - 不 include hdf/、不 include osal/（R3）
 *   - 没有任何 #ifdef（A3 指标）
 *   - 不写死设备路径，只用角色
 *   - 不自己起线程，周期用事件
 *
 * 启动顺序显式登记到生命周期，而不是靠人记 main 里调用的先后。
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"              /* 生成物：引脚宏 + board_register() */
#include "fnd_ability.h"
#include "fnd_boot.h"
#include "eos_version.h"        /* V0.9 / V9-18：版本单源（仓库根 VERSION → CMake 注入） */
#include "fnd_lifecycle.h"
#include "fnd_task.h"           /* D-12：退出前打印任务栈水位 */
#include "samgr.h"      /* V0.7：按阶段启动服务 */
#include "log.h"                /* 只为 log_flush()：退出前把队列排空 */

#include "demo_abilities.h"

/* 板级直写串口：foundation 提供弱默认实现（native 走 _write fd=1），
 * board/mcu/<mcu>/console.c 用强定义覆盖（freertos 直写 USART）。
 * 启动打点走它，不依赖 newlib 的 stdout 状态。
 *
 * 注意不要写成 `if (sym != NULL) sym(s);`：GCC 10+ 的 -Wshadow 会把后半句
 * 误判成"声明一个同名函数"，构建直接失败（bringup.c 已踩过）。 */
void console_puts(const char *s);

#define BOOT_TRACE(s) console_puts(s)

/* 各 Ability 的构造函数在各自 .c 里，这里只做注册 */
const fnd_ability_t *demo_ability_heartbeat(void);
const fnd_ability_t *demo_ability_led(void);
const fnd_ability_t *demo_ability_diag(void);
const fnd_ability_t *demo_ability_sensor(void);

int demo_abilities_register(void)
{
    const fnd_ability_t *abs[5] = {
        demo_ability_heartbeat(), demo_ability_led(), demo_ability_diag(),
        demo_ability_sensor(), demo_ability_persist(),
    };
    for (int i = 0; i < 5; i++) {
        if (abs[i] == NULL) return FND_E_STATE;
        if (fnd_ability_register(abs[i]) != FND_OK) return FND_E_STATE;
    }
    return FND_OK;
}

static uint32_t parse_ticks(int argc, char **argv)
{
    uint32_t ticks = 10;                 /* 默认 10 tick ≈ 1 s */

    /* 裸机上 argc/argv 没有意义（startup 已清零）。这里再守一道：
       V0.5 实测 QEMU 里复位后 r0/r1 是垃圾值，argc 恰好 >0、argv 是野指针，
       strncmp 直接 Data Abort —— 而且崩在 printf 之前，表现为"零输出"。
       防御放在被调用方，比只靠调用方清零更难被后续改动破坏。 */
    if (argc <= 0 || argv == NULL) return ticks;

    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], "--ticks", 7) == 0 && (i + 1) < argc) {
            long v = strtol(argv[i + 1], NULL, 10);
            if (v > 0 && v < 100000) ticks = (uint32_t)v;
        }
    }
    return ticks;
}

/*
 * V0.9 / V9-2（L-2）：板级最小自检钩子。
 * 默认弱实现无操作；ESP32-S3 宿主（esp32/main/eos_main.c）强定义覆盖，
 * 在常驻循环入口做一次 I2C 探测 / PWM 占空比设置并输出 <buf>。
 * 返回 0 表示完成（结果以文本写进 buf，不阻断启动）。
 */
__attribute__((weak)) int demo_board_selftest(char *buf, size_t cap)
{
    (void)buf;
    (void)cap;
    return 0;
}

/*
 * 常驻循环（仅当 fnd_boot_resident_requested() != 0 时进入）：
 *   - 不销毁 Ability / 服务，心跳定时器持续累加
 *   - 每 1 s 打印 [stack] 栈水位 + [resident] 心跳/翻转计数
 * 判据 V9-2：>30 s 无重启、[stack] 周期输出、heartbeats 持续增长。
 */
static void demo_resident_loop(void)
{
    char sbuf[256];
    sbuf[0] = '\0';

    fnd_printf("[resident] 常驻模式进入（周期 1 s：心跳 / 栈水位）\n");
    (void)demo_board_selftest(sbuf, sizeof(sbuf));
    if (sbuf[0] != '\0') fnd_printf("%s", sbuf);

    uint32_t sec = 0u;
    for (;;) {
        fnd_sleep_ms(1000u);
        sec++;
        if (fnd_task_dump(sbuf, sizeof(sbuf)) > 0u)
            fnd_printf("[stack] %s", sbuf);
        fnd_printf("[resident] t=%us heartbeats=%u led_toggles=%u fw_beats=%u\n",
                   (unsigned)sec, (unsigned)demo_diag_heartbeats(),
                   (unsigned)demo_led_toggles(), (unsigned)demo_fw_beats());
        log_flush();
    }
}

int main(int argc, char **argv)
{
    /* ─── 启动打点（裸机直写串口，不经 stdio）───
       QEMU 上曾出现"串口只有 [clock] WARN、demo 标题一个字没有"：
       无法区分是 main 没进来，还是 printf 的字被扣在缓冲区。
       这三行把区间切开，一眼看出停在哪。 */
    fnd_boot_time_mark();                 /* G-4 / C6：启动耗时基准（最先） */
    BOOT_TRACE("[trace] main enter\r\n");

    /* 这里原本有 __sinit(_impure_ptr) + setvbuf(_IONBF)，都删了。
     *
     * 它们只在"用 printf 往 stdout 写字"时才需要。现在的输出路径是：
     *   启动日志：fnd_printf → vsnprintf + console_puts（直写串口，不碰 stdout）
     *   demo done：printf，但它在 fnd_boot_scheduler() 之后；freertos 不返回，
     *              只有 native 走到 —— 而 native 用 glibc 自带完整 stdio
     *
     * 保留反而有害：
     *   1. __sinit / _impure_ptr 是 newlib 内部符号，glibc 没有 —— native
     *      （S2a/S2c/S2d）链接直接失败
     *   2. setvbuf 在裸机上走 newlib 内部的 CHECK_INIT / _fflush_r 路径，
     *      而启动文件没有 crt0 的 _start，stdio 的锁与缓冲状态不完整 ——
     *      QEMU 实测停在这一行之后，SVC handler 从空栈弹 0 → INVSTATE
     */

    uint32_t ticks = parse_ticks(argc, argv);

    fnd_printf("=== Ocean_eOS demo (board=%s) ===\n", BOARD_NAME);
    /* V0.9 / V9-18：版本单源生效——构建产物打印的版本即仓库根 VERSION（check_release 核对） */
    fnd_printf("[boot] 固件 Ocean_eOS V%s（API %u）\n",
               eos_version(), (unsigned)eos_api_version());

#if defined(EOS_ISR_GUARD_SELFTEST) && EOS_ISR_GUARD_SELFTEST
    /* V6-2 / T14 的 ARM 侧实证（只在这个变体里编进来）：
     * 句柄在 EARLY 建好，断言由 vApplicationTickHook 在 SysTick ISR 里做，
     * 结果打到串口，由 verify_all 的 S4c 读 [isr-guard] PASS/FAIL。
     * 见 tests/exam/isr_guard_selftest.c。 */
    {
        extern int isr_guard_selftest_init(void);
        if (fnd_lifecycle_register(FND_INIT_EARLY, isr_guard_selftest_init, "isr_guard") != FND_OK)
            return 1;
    }
#endif

    /* 显式登记：谁在什么时候初始化，一眼可读，不藏在 main 的调用顺序里 */
    if (fnd_lifecycle_register(FND_INIT_EARLY,     board_register,       "board")     != FND_OK ||
        /* V0.9 D-7：六个组件只登记 AUTO 描述符（REGISTERED），由 fnd_boot_* 各阶段编排启动 */
        fnd_lifecycle_register(FND_INIT_EARLY,     demo_components_register, "components") != FND_OK ||
        fnd_lifecycle_register(FND_INIT_SERVICE,   fnd_boot_core,        "fnd.core")  != FND_OK ||
        /* log 必须排在 fnd.core 之后：log_init 会 fnd_task_spawn 一条 drain 线程 */
        fnd_lifecycle_register(FND_INIT_SERVICE,   demo_log_init,        "log")       != FND_OK ||
        fnd_lifecycle_register(FND_INIT_DEVICE,    fnd_boot_devices,     "hdf")       != FND_OK)
        return 1;

    if (demo_abilities_register() != FND_OK) {
        fnd_printf("Ability 注册失败\n");
        return 1;
    }

    /* V0.8 / V8-7：至少一个 App 走业务框架层（fnd_app + launcher + ctx） */
    if (demo_fw_register() != FND_OK) {
        fnd_printf("框架 App 注册失败\n");
        return 1;
    }

    if (fnd_lifecycle_register(FND_INIT_ABILITY, demo_fw_start,      "apps")      != FND_OK ||
        fnd_lifecycle_register(FND_INIT_ABILITY, fnd_ability_start_all, "abilities") != FND_OK ||
        fnd_lifecycle_register(FND_INIT_READY,   fnd_boot_summary,   "summary")    != FND_OK)
        return 1;

    int rc = fnd_lifecycle_run_all();
    if (rc != FND_OK) {
        /* 启动失败时把每个 Ability 的状态与错误码打出来：
         * "没启动"和"启动失败"在状态机里是两件事，只有 dump 能区分。 */
        char dump[512];
        if (fnd_ability_dump(dump, sizeof(dump)) > 0)
            fnd_printf("Ability 状态：\n%s", dump);
        fnd_printf("启动失败：%d（早期阶段失败意味着地基没通）\n", rc);
        return 1;
    }

    /* V0.9 D-7：阶段编排已内联进 fnd_boot_{core,devices,summary}：
     *   fnd_boot_core    → run_stage(SERVICE)  （log）
     *   fnd_boot_devices → run_stage(DEVICE)   （kv/fs/net，deps devmgr）
     *   fnd_boot_summary → run_stage(READY)    （proto/ota/dist）
     * lifecycle 跑完时各阶段 AUTO 服务已按 stage/deps 启动；不再在此重复调用
     * （重复 run_stage 会重试 FAULT 服务如无存储板上的 kv）。 */

#if defined(EOS_DIST_LINK) && EOS_DIST_LINK
    /* 节点间链路（V7-6）。放在 run_stage 之后：dist 的注册要依赖 SAMGR 已就绪，
     * 轮询任务要依赖 runtime 的任务池已起来。
     * 失败不阻断启动 —— 分布式是增强能力，链路断了系统其余部分照常工作。 */
    {
        extern int dist_node_boot(void);
        if (dist_node_boot() != FND_OK)
            fnd_printf("[dist] 链路启动失败：分布式不可用（其余功能不受影响）\n");
    }
#endif

    BOOT_TRACE("[trace] lifecycle ok, starting scheduler\r\n");

#if defined(EOS_ISR_GUARD_SELFTEST) && EOS_ISR_GUARD_SELFTEST && defined(__arm__)
    /* 调度器启动前的中断状态：tick 不来只有三种可能 ——
     *   ① PRIMASK=1（某个临界区没 exit，全局屏蔽）
     *   ② BASEPRI 挡住了 SysTick 的优先级
     *   ③ CPU 频率与实际不符，SysTick 重载值离谱
     * 打出来一次就能排除前两个。 */
    {
        uint32_t pm = 0u, bp = 0u;
        __asm volatile ("mrs %0, primask" : "=r"(pm));
        __asm volatile ("mrs %0, basepri" : "=r"(bp));
        /* 前缀故意不用 [isr-guard]：那会让 verify 的 grep -m1 先命中这一行，
         * 把真正的 PASS/FAIL 挡在后面（实测踩过，判成"输出无法判定"）。 */
        fnd_printf("[isr-diag] primask=%u basepri=%u cpu_hz=%u\n",
                   (unsigned)pm, (unsigned)bp, (unsigned)BOARD_CPU_HZ);
    }
#endif

    /* 所有任务已创建、设备已挂载，启动调度器。
       freertos 下这里不返回（任务接管 CPU）；native 下立即返回，
       下面的收尾逻辑（sleep/统计/demo done）只有 native 才走得到，
       这也正是 ctest 断言所需 —— 两个平台各取所需。 */
    fnd_boot_scheduler();

    /* V0.9 / V9-2：端口声明常驻（ESP32-S3 宿主）时不销毁服务，转入常驻循环；
       native / ARM QEMU 仍走下面的收尾路径（ctest 与上板/仿真判据不变）。 */
    if (fnd_boot_resident_requested())
        demo_resident_loop();            /* 不可返回 */

    fnd_sleep_ms(ticks * 100u);          /* 心跳周期 100 ms */

    /* 日志是异步排空的：不 flush 的话最后几条会随进程退出丢掉，
       而 ctest 的正则断言读的正是 stdout。 */
    log_flush();

    uint32_t beats    = demo_diag_heartbeats();
    uint32_t toggles  = demo_led_toggles();
    uint32_t fw_beats = demo_fw_beats();

    /* D-12：把常驻任务的栈水位打出来（native 测不到时 free=n/a） */
    {
        char sbuf[256];
        if (fnd_task_dump(sbuf, sizeof(sbuf)) > 0u) fnd_printf("[stack] %s", sbuf);
    }
    demo_fw_stop();
    fnd_ability_destroy_all();

    printf("demo done: ticks=%u heartbeats=%u led_toggles=%u samples=%u boots=%u persistent=%d fw_beats=%u\n",
           (unsigned)ticks, (unsigned)beats, (unsigned)toggles,
           (unsigned)demo_sensor_samples(), (unsigned)demo_boots(),
           demo_boots_persistent(), (unsigned)fw_beats);
    return 0;
}
