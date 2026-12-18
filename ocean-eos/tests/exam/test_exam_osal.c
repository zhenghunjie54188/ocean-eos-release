/*
 * test_exam_osal.c —— 阶段性体检 · OSAL 压力与泄漏探测
 *
 * 与 tests/osal_conformance/test_osal.c 的分工：
 *   那个是**一致性**用例（换 OS 时跑，验证语义）；
 *   这个是**体检**用例（同一 OS 上跑，验证"长时间/高强度下不出问题"）。
 *   两者都在 native 端口上执行，互不替代。
 *
 * 覆盖 8 项：
 *   E1 线程创建/删除 200 次       —— 句柄/栈/tcb 是否漏
 *   E2 信号量乒乓 10000 回合      —— 唤醒是否丢、是否死锁
 *   E3 队列 5000 条 FIFO          —— 顺序与不丢
 *   E4 内存池 2000 轮分配风暴     —— 空闲块是否回到初值
 *   E5 延时精度分布               —— 三档 × 20 次，看 min/avg/max
 *   E6 超时语义矩阵               —— 0 / 1us / 5ms / FOREVER
 *   E7 临界区并发 4×5000          —— 计数必须精确
 *   E8 soak（--soak <秒>）        —— 混合负载，供 shell 侧采 RSS
 *
 * 为什么每条都自己建对象、自己删：体检要能定位到具体机制，
 * 用共享夹具会让"哪一项在漏"变得不可分辨。
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kal.h"

/* ─────────────────────────── 微型框架 ─────────────────────────── */

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); fflush(stdout); }

static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

/* ─────────────────────────── 静态内存 ─────────────────────────── */

#define ALIGN16 __attribute__((aligned(16)))

typedef struct { uint64_t w[64]; }  ALIGN16 tcb_t;     /* 512 B   */
typedef struct { uint64_t w[4096]; } ALIGN16 stack_t;  /* 32 KB   */

static tcb_t   g_tcb[8];
static stack_t g_stack[8];
static uint8_t g_sem[16][256];
static uint8_t g_qmem[8192];
static uint8_t g_pmem[8192];

static uint64_t now_ms(void) { return osal_time_us() / 1000ull; }

/* ═══════════════ E1 线程创建/删除 200 次 ═══════════════ */

static osal_sem_t g_e1_sem;

static void e1_worker(void *arg)
{
    (void)arg;
    osal_sem_post(g_e1_sem);
    osal_thread_exit();
}

static void exam_thread_churn(void)
{
    t_begin("E1 线程创建/删除 200 次");

    CHECK(osal_sem_create_static(&g_e1_sem, "e1", 0, 200, g_sem[0]) == OSAL_OK, "sem 创建失败");

    osal_thread_cfg_t cfg = { .name = "e1w", .fn = e1_worker, .arg = NULL,
                              .stack_bytes = 16 * 1024, .prio = 2, .flags = 0 };

    for (int i = 0; i < 200; i++) {
        osal_thread_t th;
        int rc = osal_thread_create_static(&th, &cfg, &g_stack[0], &g_tcb[0]);
        CHECK(rc == OSAL_OK, "第 %d 次创建失败 rc=%d（疑似句柄/栈泄漏）", i, rc);
        CHECK(osal_sem_wait(g_e1_sem, 3000000) == OSAL_OK, "第 %d 次线程未运行", i);
        CHECK(osal_thread_delete(th) == OSAL_OK, "第 %d 次删除失败", i);
    }

    /* 200 次都成功后，sem 计数应为 0（每次 wait 都消费掉一个 post） */
    CHECK(osal_sem_count(g_e1_sem) == 0, "sem 计数残留 %u", (unsigned)osal_sem_count(g_e1_sem));
    t_pass();
}

/* ═══════════════ E2 信号量乒乓 ═══════════════ */

#define E2_ROUNDS 10000

static osal_sem_t g_ping, g_pong;

static void e2_a(void *arg)
{
    (void)arg;
    for (;;) {
        if (osal_sem_wait(g_ping, OSAL_WAIT_FOREVER) != OSAL_OK) break;
        osal_sem_post(g_pong);
    }
    osal_thread_exit();
}

static void e2_b(void *arg)
{
    (void)arg;
    for (;;) {
        if (osal_sem_wait(g_pong, OSAL_WAIT_FOREVER) != OSAL_OK) break;
        osal_sem_post(g_ping);
    }
    osal_thread_exit();
}

static void exam_sem_pingpong(void)
{
    t_begin("E2 信号量乒乓 10000 回合");

    CHECK(osal_sem_create_static(&g_ping, "ping", 0, 1, g_sem[1]) == OSAL_OK, "ping 创建失败");
    CHECK(osal_sem_create_static(&g_pong, "pong", 0, 1, g_sem[2]) == OSAL_OK, "pong 创建失败");

    osal_thread_cfg_t cfg = { .name = "pp", .fn = e2_a, .arg = NULL,
                              .stack_bytes = 16 * 1024, .prio = 3, .flags = 0 };
    osal_thread_t ta, tb;
    CHECK(osal_thread_create_static(&ta, &cfg, &g_stack[1], &g_tcb[1]) == OSAL_OK, "线程 a 失败");
    cfg.fn = e2_b;
    CHECK(osal_thread_create_static(&tb, &cfg, &g_stack[2], &g_tcb[2]) == OSAL_OK, "线程 b 失败");

    uint64_t t0 = now_ms();
    for (int i = 0; i < E2_ROUNDS; i++) {
        CHECK(osal_sem_post(g_ping) == OSAL_OK, "第 %d 回合 post 失败（可能丢失唤醒）", i);
        if (osal_sem_wait(g_pong, 2000000) != OSAL_OK) {
            t_fail("第 %d 回合等待超时（死锁或丢唤醒）", i);
            (void)osal_thread_delete(ta);
            (void)osal_thread_delete(tb);
            return;
        }
    }
    uint64_t dt = now_ms() - t0;

    (void)osal_thread_delete(ta);
    (void)osal_thread_delete(tb);

    printf("  [E2] %d 回合 / %lu ms（%.1f 回合/ms）\n",
           E2_ROUNDS, (unsigned long)dt,
           (dt > 0) ? (double)E2_ROUNDS / (double)dt : 0.0);
    t_pass();
}

/* ═══════════════ E3 队列 FIFO ═══════════════ */

#define E3_ITEMS 5000

static osal_queue_t g_q;
static osal_sem_t   g_prod_done;

static void e3_producer(void *arg)
{
    (void)arg;
    for (int i = 0; i < E3_ITEMS; i++) {
        if (osal_queue_put(g_q, &i, 2000000) != OSAL_OK) break;
    }
    osal_sem_post(g_prod_done);
    osal_thread_exit();
}

static void exam_queue_fifo(void)
{
    t_begin("E3 队列 5000 条 FIFO");

    CHECK(osal_queue_create_static(&g_q, "e3q", sizeof(int), 16, g_qmem) == OSAL_OK, "队列创建失败");
    CHECK(osal_sem_create_static(&g_prod_done, "e3d", 0, 1, g_sem[3]) == OSAL_OK, "sem 创建失败");

    osal_thread_cfg_t cfg = { .name = "e3p", .fn = e3_producer, .arg = NULL,
                              .stack_bytes = 16 * 1024, .prio = 3, .flags = 0 };
    osal_thread_t tp;
    CHECK(osal_thread_create_static(&tp, &cfg, &g_stack[3], &g_tcb[3]) == OSAL_OK, "生产者创建失败");

    for (int expect = 0; expect < E3_ITEMS; expect++) {
        int v = -1;
        int rc = osal_queue_get(g_q, &v, 2000000);
        if (rc != OSAL_OK) { t_fail("第 %d 条取不到 rc=%d", expect, rc); return; }
        if (v != expect) {
            t_fail("顺序错：期望 %d 实得 %d（队列丢包或乱序）", expect, v);
            return;
        }
    }

    CHECK(osal_sem_wait(g_prod_done, 3000000) == OSAL_OK, "生产者未结束");
    CHECK(osal_queue_count(g_q) == 0, "队列残留 %u 条", (unsigned)osal_queue_count(g_q));
    (void)osal_thread_delete(tp);
    t_pass();
}

/* ═══════════════ E4 内存池分配风暴 ═══════════════ */

static void exam_mpool_storm(void)
{
    t_begin("E4 内存池 2000 轮分配风暴");

    osal_mpool_t p;
    CHECK(osal_mpool_create_static(&p, "e4", 64, 16, g_pmem) == OSAL_OK, "池创建失败");
    CHECK(osal_mpool_free_count(p) == 16, "初始空闲数 %u != 16", (unsigned)osal_mpool_free_count(p));

    for (int r = 0; r < 2000; r++) {
        void *blk[16];
        for (int i = 0; i < 16; i++) {
            blk[i] = osal_mpool_alloc(p, 0);
            CHECK(blk[i] != NULL, "第 %d 轮第 %d 块分配失败（空闲 %u）",
                  r, i, (unsigned)osal_mpool_free_count(p));
        }
        CHECK(osal_mpool_alloc(p, 0) == NULL, "第 %d 轮：满池仍分配成功", r);
        for (int i = 0; i < 16; i++) {
            CHECK(osal_mpool_free(p, blk[i]) == OSAL_OK, "第 %d 轮第 %d 块释放失败", r, i);
        }
        CHECK(osal_mpool_free_count(p) == 16, "第 %d 轮后空闲数 %u != 16（块泄漏）",
              r, (unsigned)osal_mpool_free_count(p));
    }
    t_pass();
}

/* ═══════════════ E5 延时精度分布 ═══════════════ */

static void exam_sleep_accuracy(void)
{
    t_begin("E5 延时精度分布（1/5/10 ms × 20 次）");

    static const uint32_t req_us[3] = { 1000, 5000, 10000 };

    for (int k = 0; k < 3; k++) {
        uint64_t min = UINT64_MAX, max = 0, sum = 0;
        for (int i = 0; i < 20; i++) {
            uint64_t actual = 0;
            CHECK(osal_thread_sleep_us(req_us[k], &actual) == OSAL_OK, "sleep 失败");
            if (actual < min) min = actual;
            if (actual > max) max = actual;
            sum += actual;
        }
        uint64_t avg = sum / 20;
        printf("  [E5] 请求 %5u us → min %6lu / avg %6lu / max %6lu us\n",
               req_us[k], (unsigned long)min, (unsigned long)avg,
               (unsigned long)max);

        /* 判据放宽：平均不低于请求的 80%，最长不超过请求的 20 倍 + 20 ms。
         * 体检要抓的是"差一个数量级"，不是抖动——后者在共享 CI 上必然误报。 */
        CHECK(avg * 10 >= (uint64_t)req_us[k] * 8,
              "请求 %u us 平均只有 %lu us（偏短，疑似未真睡）",
              req_us[k], (unsigned long)avg);
        CHECK(max <= (uint64_t)req_us[k] * 20 + 20000,
              "请求 %u us 最长 %lu us（超 20 倍，疑似被长时间抢占或调度异常）",
              req_us[k], (unsigned long)max);
    }
    t_pass();
}

/* ═══════════════ E6 超时语义矩阵 ═══════════════ */

static osal_sem_t g_e6_sem;

static void e6_poster(void *arg)
{
    uint32_t delay_ms = (uint32_t)(uintptr_t)arg;
    osal_thread_sleep_us((uint64_t)delay_ms * 1000ull, NULL);
    osal_sem_post(g_e6_sem);
    osal_thread_exit();
}

static void exam_timeout_matrix(void)
{
    t_begin("E6 超时语义矩阵（0 / 1us / 5ms / FOREVER）");

    CHECK(osal_sem_create_static(&g_e6_sem, "e6", 0, 1, g_sem[4]) == OSAL_OK, "sem 创建失败");

    /* timeout=0：立即返回 TIMEOUT，不得睡眠 */
    uint64_t t0 = now_ms();
    CHECK(osal_sem_wait(g_e6_sem, 0) == OSAL_E_TIMEOUT, "timeout=0 应 TIMEOUT");
    CHECK(now_ms() - t0 < 5, "timeout=0 耗时 %lu ms（不该阻塞）", (unsigned long)(now_ms() - t0));

    /* timeout=1us：远小于一个 tick，仍必须返回 TIMEOUT 而不是永久等待 */
    t0 = now_ms();
    CHECK(osal_sem_wait(g_e6_sem, 1) == OSAL_E_TIMEOUT, "timeout=1us 应 TIMEOUT");
    CHECK(now_ms() - t0 < 20, "timeout=1us 耗时 %lu ms（向上取整失败？）",
          (unsigned long)(now_ms() - t0));

    /* timeout=5ms：应在 [3, 100] ms 内返回 TIMEOUT */
    t0 = now_ms();
    CHECK(osal_sem_wait(g_e6_sem, 5000) == OSAL_E_TIMEOUT, "timeout=5ms 应 TIMEOUT");
    uint64_t el = now_ms() - t0;
    CHECK(el >= 3 && el <= 100, "timeout=5ms 实际 %lu ms", (unsigned long)el);

    /* FOREVER：由助手线程 30 ms 后 post，应返回 OK 且耗时 ~30 ms */
    osal_thread_cfg_t cfg = { .name = "e6p", .fn = e6_poster,
                              .arg = (void *)(uintptr_t)30, .stack_bytes = 16 * 1024,
                              .prio = 3, .flags = 0 };
    osal_thread_t tp;
    CHECK(osal_thread_create_static(&tp, &cfg, &g_stack[4], &g_tcb[4]) == OSAL_OK, "助手线程失败");
    t0 = now_ms();
    CHECK(osal_sem_wait(g_e6_sem, OSAL_WAIT_FOREVER) == OSAL_OK, "FOREVER 未等到 post");
    el = now_ms() - t0;
    CHECK(el >= 20 && el <= 200, "FOREVER 等到 post 用了 %lu ms（期望 ~30）", (unsigned long)el);
    (void)osal_thread_delete(tp);
    t_pass();
}

/* ═══════════════ E7 临界区并发 ═══════════════ */

#define E7_THREADS 4
#define E7_LOOPS   5000

static volatile uint32_t g_crit_cnt;

static void e7_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < E7_LOOPS; i++) {
        osal_crit_key_t k = osal_crit_enter();
        g_crit_cnt++;
        osal_crit_exit(k);
    }
    osal_thread_exit();
}

static void exam_crit_concurrency(void)
{
    t_begin("E7 临界区并发 4×5000");

    g_crit_cnt = 0;
    osal_thread_cfg_t cfg = { .name = "e7", .fn = e7_worker, .arg = NULL,
                              .stack_bytes = 16 * 1024, .prio = 4, .flags = 0 };
    osal_thread_t th[E7_THREADS];
    for (int i = 0; i < E7_THREADS; i++) {
        CHECK(osal_thread_create_static(&th[i], &cfg, &g_stack[i], &g_tcb[i]) == OSAL_OK,
              "线程 %d 创建失败", i);
    }

    /* 等它们自然结束：轮询计数 + 超时兜底（线程函数里已 osal_thread_exit） */
    uint64_t t0 = now_ms();
    while (g_crit_cnt < (uint32_t)(E7_THREADS * E7_LOOPS) && now_ms() - t0 < 10000) {
        osal_thread_sleep_us(1000, NULL);
    }
    CHECK(g_crit_cnt == (uint32_t)(E7_THREADS * E7_LOOPS),
          "计数 %u != %d（临界区未排他）",
          (unsigned)g_crit_cnt, E7_THREADS * E7_LOOPS);

    for (int i = 0; i < E7_THREADS; i++) (void)osal_thread_delete(th[i]);
    t_pass();
}

/* ═══════════════ E8 soak ═══════════════ */

static int run_soak(int seconds)
{
    printf("[ SOAK     ] 混合负载 %d 秒（供 shell 侧采样 RSS）\n", seconds);

    osal_sem_t s;
    osal_queue_t q;
    osal_mpool_t p;
    if (osal_sem_create_static(&s, "soak_s", 0, 1, g_sem[5]) != OSAL_OK) return 1;
    if (osal_queue_create_static(&q, "soak_q", sizeof(int), 8, g_qmem) != OSAL_OK) return 1;
    if (osal_mpool_create_static(&p, "soak_p", 32, 8, g_pmem) != OSAL_OK) return 1;

    uint64_t end = now_ms() + (uint64_t)seconds * 1000ull;
    uint32_t loop = 0;
    while (now_ms() < end) {
        int v = (int)(loop & 0x7F);
        (void)osal_queue_put(q, &v, 0);
        (void)osal_queue_get(q, &v, 0);
        void *b = osal_mpool_alloc(p, 0);
        if (b != NULL) (void)osal_mpool_free(p, b);
        (void)osal_sem_post(s);
        (void)osal_sem_wait(s, 0);
        osal_crit_key_t k = osal_crit_enter();
        g_crit_cnt++;
        osal_crit_exit(k);
        loop++;
        if ((loop % 2000u) == 0u) {
            printf("  [SOAK] loop=%u queue=%u pool_free=%u\n",
                   (unsigned)loop, (unsigned)osal_queue_count(q),
                   (unsigned)osal_mpool_free_count(p));
            fflush(stdout);
        }
    }
    printf("[ SOAK     ] 结束，共 %u 轮；queue=%u（应为 0），pool_free=%u（应为 8）\n",
           (unsigned)loop, (unsigned)osal_queue_count(q),
           (unsigned)osal_mpool_free_count(p));
    return (osal_queue_count(q) == 0 && osal_mpool_free_count(p) == 8) ? 0 : 1;
}

/* ─────────────────────────── main ─────────────────────────── */

int main(int argc, char **argv)
{
    printf("=== 阶段性体检 · OSAL 压力与泄漏 ===\n");
    printf("caps=0x%08X  OSAL_PRIO_MAX=%u\n\n", osal_caps(), (unsigned)OSAL_PRIO_MAX);

    if (osal_init() != OSAL_OK) { printf("osal_init 失败\n"); return 1; }

    if (argc >= 3 && strcmp(argv[1], "--soak") == 0) {
        return run_soak(atoi(argv[2]));
    }

    exam_thread_churn();
    exam_sem_pingpong();
    exam_queue_fifo();
    exam_mpool_storm();
    exam_sleep_accuracy();
    exam_timeout_matrix();
    exam_crit_concurrency();

    printf("\n─────────────────────────────\n");
    printf("EXAM PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
