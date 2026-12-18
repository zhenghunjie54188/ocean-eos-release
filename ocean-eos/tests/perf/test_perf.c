/*
 * test_perf.c —— 性能基线采集（native；V0.9 / V9-4 L-4）
 *
 * 输出机器可读行（由 tools/perf_baseline.sh 采集回填 docs/output/developer/06-性能基线.md）：
 *   [perf] cs_rounds=N cs_us_per_switch=X
 *   [perf] tick_samples=N tick_avg_us=X tick_jitter_max_us=Y
 *
 * 测法口径（写进文档，换机器不能直接比绝对值，只比同机趋势）：
 *   - 上下文切换：主线程 ↔ 工作线程 信号量乒乓。1 回合 = post(ping) + wait(pong)，
 *     计 2 次切换（主→工、工→主）；N 回合总耗时 / (2N)。
 *   - tick 抖动：连续 osal_thread_sleep_us(1000) N 次，统计每次实际间隔与 1000 us
 *     偏差绝对值的最大值；非实时 Linux 调度下抖动只代表宿主环境量级。
 *
 * 本用例只断言“能测出数且有量级”（>0 且 < 1 s/次 这种明显错误会被拦），
 * 阈值不卡绝对值——否则换台 VM 就假红（与 exam_ 系列同一原则）。
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "kal.h"

#define CS_ROUNDS    2000
#define TICK_SAMPLES 200

#define ALIGN16 __attribute__((aligned(16)))
typedef struct { uint64_t w[64]; }  ALIGN16 perf_tcb_t;     /* 512 B  */
typedef struct { uint64_t w[4096]; } ALIGN16 perf_stack_t;  /* 32 KB  */

static perf_tcb_t   g_tcb[2];
static perf_stack_t g_stack[2];
static uint8_t  g_sem[3][256];
static osal_sem_t g_ping, g_pong, g_done;
static volatile int g_stop;

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (osal_sem_wait(g_ping, OSAL_WAIT_FOREVER) != OSAL_OK) break;
        if (g_stop) break;
        (void)osal_sem_post(g_pong);
    }
    (void)osal_sem_post(g_done);
    osal_thread_exit();
}

static int measure_cs(void)
{
    if (osal_sem_create_static(&g_ping, "ping", 0, 1, g_sem[0]) != OSAL_OK) return -1;
    if (osal_sem_create_static(&g_pong, "pong", 0, 1, g_sem[1]) != OSAL_OK) return -1;
    if (osal_sem_create_static(&g_done, "done", 0, 1, g_sem[2]) != OSAL_OK) return -1;

    g_stop = 0;
    osal_thread_cfg_t cfg = { .name = "perf_peer", .fn = worker, .arg = NULL,
                              .stack_bytes = 16 * 1024, .prio = 3, .flags = 0 };
    osal_thread_t th;
    if (osal_thread_create_static(&th, &cfg, &g_stack[0], &g_tcb[0]) != OSAL_OK) return -1;

    uint64_t t0 = osal_time_us();
    int fail = 0;
    for (int i = 0; i < CS_ROUNDS; i++) {
        if (osal_sem_post(g_ping) != OSAL_OK ||
            osal_sem_wait(g_pong, 2000000) != OSAL_OK) { fail = 1; break; }
    }
    uint64_t dt = osal_time_us() - t0;

    g_stop = 1;
    (void)osal_sem_post(g_ping);
    (void)osal_sem_wait(g_done, 2000000);
    (void)osal_thread_delete(th);
    if (fail) return -1;

    /* 1 回合 = 2 次切换；单位微秒（保留 3 位小数） */
    uint64_t per = (dt * 1000ull) / (uint64_t)(2 * CS_ROUNDS);
    printf("[perf] cs_rounds=%d cs_us_per_switch=%llu.%03llu\n",
           CS_ROUNDS, (unsigned long long)(per / 1000ull),
           (unsigned long long)(per % 1000ull));
    return (dt > 0u && per > 0u) ? 0 : -1;
}

static int measure_tick(void)
{
    uint64_t worst = 0, sum = 0;
    for (int i = 0; i < TICK_SAMPLES; i++) {
        uint64_t a = osal_time_us();
        osal_thread_sleep_us(1000ull, NULL);
        uint64_t b = osal_time_us();
        uint64_t d = b - a;
        uint64_t dev = (d > 1000ull) ? (d - 1000ull) : (1000ull - d);
        if (dev > worst) worst = dev;
        sum += d;
        if (d > 1000000ull) return -1;          /* 明显异常：>1 s 一次 1ms sleep */
    }
    printf("[perf] tick_samples=%d tick_avg_us=%llu tick_jitter_max_us=%llu\n",
           TICK_SAMPLES, (unsigned long long)(sum / TICK_SAMPLES),
           (unsigned long long)worst);
    return 0;
}

int main(void)
{
    printf("=== 性能基线采集（native）===\n");
    int a = measure_cs();
    int b = measure_tick();
    printf("perf %s\n", (a == 0 && b == 0) ? "PASS" : "FAIL");
    return (a == 0 && b == 0) ? 0 : 1;
}
