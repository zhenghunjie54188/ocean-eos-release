/*
 * test_osal.c —— OSAL 端口一致性用例（T1–T16）
 *
 * 目的：同一份用例跑所有 port（native / FreeRTOS / Zephyr / RT-Thread / 裸机），
 *       全绿才说明"可换 OS"不是口号。这是架构 03 §3.8 的落地实现。
 *
 * 判定规则：
 *   PASS  —— 断言通过
 *   SKIP  —— 该 port 不具备所需能力位（如 native 无 ISR_API），**不算失败**
 *   FAIL  —— 断言失败，进程退出码 1
 *
 * 注意：SKIP 必须打印原因。不允许"静默跳过"——那等于把降级藏起来。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "kal.h"

/* ─────────────────────────── 微型测试框架 ─────────────────────────── */

static int g_pass, g_fail, g_skip;
static const char *g_cur;

static void t_begin(const char *name)
{
    g_cur = name;
    printf("[ RUN      ] %s\n", name);
    fflush(stdout);
}

static void t_pass(void)  { g_pass++; printf("[       OK ] %s\n", g_cur); }
static void t_skip(const char *why) { g_skip++; printf("[     SKIP ] %s  (%s)\n", g_cur, why); }
static void t_fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#include <stdarg.h>
static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

/* ─────────────── 接管 weak 的 osal_panic（T7 需要）───────────────
 *
 * C4 要求"线程函数 return 即违规，必须明确报错"。生产实现是 fail-fast（panic → abort），
 * 但 T7 要验证的是"报错之后系统没有跑飞"，abort 一发生就没法验证了。
 *
 * 折中：只在 T7 窗口内（g_expect_panic=1）把 panic 降级为"记账 + 结束违规线程"，
 * 其余时刻一律保持 fail-fast —— 否则真 bug 会被静默吞掉，那比测不出来更糟。
 */
static volatile uint32_t g_panics;
static volatile int      g_expect_panic;

void osal_panic(const char *file, int line, const char *expr, const char *msg)
{
    g_panics++;
    printf("[  PANIC   ] %s:%d %s (%s)\n", file, line, expr, msg ? msg : "");
    fflush(stdout);
    if (g_expect_panic) osal_thread_exit();     /* 兜住：只结束违规线程 */
    abort();
}

/* ─────────────────────────── 静态内存（零堆） ─────────────────────────── */

#define ALIGN16 __attribute__((aligned(16)))

typedef struct { uint64_t w[64]; } ALIGN16 mem_tcb_t;      /* 线程控制块池 */
typedef struct { uint64_t w[1024]; } ALIGN16 mem_big_t;    /* 队列/池控制块 */
/* 栈占位：**必须 ≥ 用例请求的最大 stack_bytes（当前 64 KB）**。
 * 曾经写成 2048 word（16 KB）并注明"native 不真正使用"——那是 native 的假象：
 * FreeRTOS 端口会把 Thread_t 写到 stack + uxStackSize 处，缓冲区不够就越界写。
 * 越界落在相邻静态变量上，所以 T1–T3 不一定当场崩；到 T4 同时建两个线程，
 * 踩坏了别的 TCB 才段错误——这类问题最难查，只能靠缓冲区尺寸本身站得住。 */
typedef struct { uint64_t w[8192]; } ALIGN16 mem_stack_t;  /* 8192 × 8 B = 64 KB */

static mem_tcb_t   g_tcb[8];
static mem_big_t   g_big[4];
static mem_stack_t g_stack[4];
static uint8_t     g_sem_mem[17][256];   /* T16 额外要 5 个信号量，不跟前 15 项抢复用 */
static uint8_t     g_event_mem[2][256];
static uint8_t     g_mutex_mem[3][256];   /* T16 要一个与 T13/T15 互不干扰的互斥量 */

/* ─────────────────────────── 通用工具 ─────────────────────────── */

static void sleep_ms(uint32_t ms)
{
    osal_thread_sleep_us((uint64_t)ms * 1000ull, NULL);
}

static uint64_t now_ms(void)
{
    return osal_time_us() / 1000ull;
}

/* ═════════════════════ T1 优先级映射双向正确 ═════════════════════ */

/* C4：线程函数不得 return，结束前必须 osal_thread_exit()。
 * native 端口下 return 只是悄悄结束 pthread，看不出问题；
 * FreeRTOS 端口会 osal_panic("thread function returned") —— T1 首次在真实内核上跑就炸在这里。
 * 这是用例自身的缺陷，不是端口缺陷。 */
static void t1_worker(void *arg)
{
    osal_sem_post((osal_sem_t)arg);
    osal_thread_exit();
}

static void test_priority_mapping(void)
{
    t_begin("T1 优先级映射双向正确");

    osal_sem_t done;
    CHECK(osal_sem_create_static(&done, "t1", 0, 1, g_sem_mem[0]) == OSAL_OK,
          "sem create 失败");

    osal_thread_cfg_t cfg = { .name = "t1w", .fn = t1_worker, .arg = done,
                              .stack_bytes = 64 * 1024, .prio = 0, .flags = 0 };
    osal_thread_t th;
    CHECK(osal_thread_create_static(&th, &cfg, &g_stack[0], &g_tcb[0]) == OSAL_OK,
          "thread create 失败");
    CHECK(osal_sem_wait(done, 1000000) == OSAL_OK, "线程未启动");

    /* 取值范围全跑一遍：方向（0 最低、越大越高）由 prio_get 原样回读来校验 */
    for (uint8_t p = 0; p < OSAL_PRIO_MAX; p++) {
        CHECK(osal_thread_prio_set(th, p) == OSAL_OK, "prio_set(%u) 失败", p);
        uint8_t got = osal_thread_prio_get(th);
        CHECK(got == p, "prio 回读不一致：设 %u 得 %u", p, got);
    }
    CHECK(osal_thread_prio_set(th, OSAL_PRIO_MAX) == OSAL_E_INVAL,
          "越界优先级未被拒绝（应返回 OSAL_E_INVAL）");

    osal_thread_delete(th);
    t_pass();
}

/* ═════════════════════ T2 栈单位换算（字节，不是 word） ═════════════════════ */

static void t2_worker(void *arg)
{
    void **a = (void **)arg;          /* a[0]=&flag, a[1]=sem */
    *(volatile int *)a[0] = 1;
    osal_sem_post((osal_sem_t)a[1]);
    osal_thread_exit();
}

static void test_stack_unit(void)
{
    t_begin("T2 栈单位为字节");

    volatile int flag = 0;
    void *args[2] = { (void *)&flag, NULL };
    osal_sem_t done;
    CHECK(osal_sem_create_static(&done, "t2", 0, 1, g_sem_mem[1]) == OSAL_OK, "sem create 失败");
    args[1] = done;

    /* 3000 不是 4 的倍数：若 port 误按 word 解释会超配 4 倍或直接失败 */
    osal_thread_cfg_t cfg = { .name = "t2w", .fn = t2_worker, .arg = args,
                              .stack_bytes = 3000, .prio = 1, .flags = 0 };
    osal_thread_t th;
    int rc = osal_thread_create_static(&th, &cfg, &g_stack[1], &g_tcb[1]);
    CHECK(rc == OSAL_OK, "栈 3000 字节创建失败（rc=%d）", rc);
    CHECK(osal_sem_wait(done, 1000000) == OSAL_OK, "线程未运行");
    CHECK(flag == 1, "线程体未执行");

    /* ── 栈水位断言（V0.1 Q4 决策①：改为跨端口语义）──
     *
     * 原断言 st.stack_free_min == 3000 等于把"请求值"当成"剩余量"：
     *   native 端口本就返回请求值（无法测水位，见其文件头降级说明）；
     *   FreeRTOS 返回 uxTaskGetStackHighWaterMark()，是剩余最小值。
     * 两者语义不同，这条断言只在 native 上成立——上板必红。
     *
     * 改成的契约：**剩余量是非负的，且不超过该任务的栈上限**。
     *   - 上板（ARM_CM4F）：0 < v <= 3000。超过 3000 只有一种可能：
     *     单位按 word 解释（4 倍），正是本条要抓的错。
     *   - freertos_posix：值来自我们给的 buffer（任务实际执行栈在 pthread 上），
     *     只要求它不超过 3000 就说明"没有按 word 多算"。
     *     注意 configMINIMAL_STACK_SIZE 会钳位：若端口最小值大于请求值，
     *     剩余量必然大于请求值——那是配置问题，已在 config/posix 里调到 128 word。
     */
    osal_thread_stat_t st;
    int rc_stat = osal_thread_stat(th, &st);
    osal_thread_delete(th);

    if (rc_stat != OSAL_OK) {
        t_skip("本 port 未实现 osal_thread_stat");
        return;
    }
    if (st.stack_free_min == 0) {
        t_skip("本 port 测不到栈水位（POSIX 端口任务栈由 pthread 分配，不在给定 buffer 内）");
        return;
    }
    CHECK(st.stack_free_min <= 3000u,
          "余量 %u 超过请求 3000：疑似把字节按 word 解释（单位换算错）",
          (unsigned)st.stack_free_min);

    t_pass();
}

/* ═════════════════════ T3 超时精度 ═════════════════════ */

static void test_timeout_accuracy(void)
{
    t_begin("T3 超时精度");

    /* 睡眠：请求 10 ms，允许 [8, 60] ms（CI 可能被抢占，上限放宽） */
    uint64_t actual = 0;
    uint64_t t0 = now_ms();
    CHECK(osal_thread_sleep_us(10000, &actual) == OSAL_OK, "sleep 失败");
    uint64_t elapsed = now_ms() - t0;
    CHECK(elapsed >= 8 && elapsed <= 60, "sleep 10ms 实际 %lu ms", (unsigned long)elapsed);
    CHECK(actual >= 8000 && actual <= 60000, "actual_us 回读 %lu", (unsigned long)actual);

    /* 信号量等待超时：请求 20 ms */
    osal_sem_t s;
    CHECK(osal_sem_create_static(&s, "t3", 0, 1, g_sem_mem[2]) == OSAL_OK, "sem create 失败");
    t0 = now_ms();
    int rc = osal_sem_wait(s, 20000);
    elapsed = now_ms() - t0;
    CHECK(rc == OSAL_E_TIMEOUT, "应返回 OSAL_E_TIMEOUT，实得 %d", rc);
    CHECK(elapsed >= 15 && elapsed <= 300, "sem 超时 20ms 实际 %lu ms",
          (unsigned long)elapsed);

    /* timeout=0 必须立即返回，不能睡 */
    t0 = now_ms();
    rc = osal_sem_wait(s, 0);
    CHECK(rc == OSAL_E_TIMEOUT, "timeout=0 应立即返回 TIMEOUT");
    CHECK(now_ms() - t0 < 5, "timeout=0 耗时过长");

    t_pass();
}

/* ═════════════════════ T4 临界区嵌套安全 ═════════════════════ */

static volatile uint32_t g_crit_counter;

static void t4_worker(void *arg)
{
    osal_sem_t done = (osal_sem_t)arg;
    for (int i = 0; i < 1000; i++) {
        osal_crit_key_t k = osal_crit_enter();
        g_crit_counter++;
        osal_crit_exit(k);
    }
    osal_sem_post(done);
    osal_thread_exit();
}

static void test_crit_nesting(void)
{
    t_begin("T4 临界区三层嵌套");

    osal_crit_key_t k1 = osal_crit_enter();
    osal_crit_key_t k2 = osal_crit_enter();
    osal_crit_key_t k3 = osal_crit_enter();
    CHECK(k1 != 0 && k2 != 0 && k3 != 0, "临界区 key 为 0，配对信息丢失");
    osal_crit_exit(k3);
    osal_crit_exit(k2);
    osal_crit_exit(k1);          /* LIFO 配对，若实现有误此处会死锁 */

    /* 并发计数：两个线程各 1000 次，结果必须精确 */
    g_crit_counter = 0;
    osal_sem_t done;
    CHECK(osal_sem_create_static(&done, "t4", 0, 2, g_sem_mem[3]) == OSAL_OK, "sem create 失败");

    osal_thread_cfg_t cfg = { .name = "t4w", .fn = t4_worker, .arg = done,
                              .stack_bytes = 64 * 1024, .prio = 2, .flags = 0 };
    osal_thread_t a, b;
    CHECK(osal_thread_create_static(&a, &cfg, &g_stack[2], &g_tcb[2]) == OSAL_OK, "线程 a 创建失败");
    CHECK(osal_thread_create_static(&b, &cfg, &g_stack[3], &g_tcb[3]) == OSAL_OK, "线程 b 创建失败");

    CHECK(osal_sem_wait(done, 3000000) == OSAL_OK, "线程 a 未完成");
    CHECK(osal_sem_wait(done, 3000000) == OSAL_OK, "线程 b 未完成");
    CHECK(g_crit_counter == 2000, "计数错乱：%u != 2000", (unsigned)g_crit_counter);

    osal_thread_delete(a);
    osal_thread_delete(b);
    t_pass();
}

/* ═════════════════════ T5 ISR 唤醒延迟 ═════════════════════ */

static void test_isr_wakeup(void)
{
    t_begin("T5 ISR 唤醒延迟");

    if (!(osal_caps() & OSAL_CAP_ISR_API)) {
        t_skip("本 port 无 OSAL_CAP_ISR_API（native 无中断上下文）");
        return;
    }
    /* FreeRTOS/Zephyr port 实现后在此打真实用例：
       在 ISR 中 osal_sem_post_from_isr，测量高优线程响应 < 2 tick。 */
    t_skip("port 已声明能力位但用例尚未实现（S2 补齐）");
}

/* ═════════════════════ T6 零堆依赖（内存池） ═════════════════════ */

static void test_mpool_no_heap(void)
{
    t_begin("T6 零堆依赖");

    /* 16 块 × 32 字节；控制块与块区都由静态内存提供 */
    osal_mpool_t p;
    CHECK(osal_mpool_create_static(&p, "t6", 32, 16, g_big[0].w) == OSAL_OK, "池创建失败");
    CHECK(osal_mpool_free_count(p) == 16, "初始空闲块数不对");

    void *blk[16];
    for (int i = 0; i < 16; i++) {
        blk[i] = osal_mpool_alloc(p, 0);
        CHECK(blk[i] != NULL, "第 %d 块分配失败", i);
    }
    CHECK(osal_mpool_free_count(p) == 0, "分配满后空闲数不为 0");
    CHECK(osal_mpool_alloc(p, 0) == NULL, "池已满却仍分配成功");

    for (int i = 0; i < 16; i++)
        CHECK(osal_mpool_free(p, blk[i]) == OSAL_OK, "第 %d 块释放失败", i);
    CHECK(osal_mpool_free_count(p) == 16, "全部释放后空闲数未回到初值");

    /* 1000 轮压力：验证不会泄漏块 */
    for (int r = 0; r < 1000; r++) {
        void *b = osal_mpool_alloc(p, 0);
        CHECK(b != NULL, "第 %d 轮分配失败", r);
        CHECK(osal_mpool_free(p, b) == OSAL_OK, "第 %d 轮释放失败", r);
    }
    CHECK(osal_mpool_free_count(p) == 16, "压力后空闲数未回到初值（块泄漏）");

    t_pass();
}

/* ═════════════════════ T7 线程返回保护（C4） ═════════════════════ */

static osal_sem_t g_t7_sem;

static void t7_returner(void *arg)
{
    (void)arg;
    osal_sem_post(g_t7_sem);
    /* 故意直接 return：违反 C4，port 必须兜住，不能让系统跑飞 */
}

static void t7_alive(void *arg) { osal_sem_post((osal_sem_t)arg); osal_thread_exit(); }

static void test_thread_return_guard(void)
{
    t_begin("T7 线程返回保护");

    CHECK(osal_sem_create_static(&g_t7_sem, "t7", 0, 2, g_sem_mem[4]) == OSAL_OK, "sem create 失败");

    osal_thread_cfg_t cfg = { .name = "t7r", .fn = t7_returner, .arg = NULL,
                              .stack_bytes = 64 * 1024, .prio = 3, .flags = 0 };
    osal_thread_t th;
    g_expect_panic = 1;                 /* 只在这个窗口内把 panic 降级为"结束线程" */
    CHECK(osal_thread_create_static(&th, &cfg, &g_stack[0], &g_tcb[4]) == OSAL_OK, "线程创建失败");
    CHECK(osal_sem_wait(g_t7_sem, 1000000) == OSAL_OK, "返回线程未执行");

    sleep_ms(30);   /* 给它返回到 trampoline 的时间 */
    g_expect_panic = 0;

    /* 违规必须被明确记录：不记 = 静默吞掉 C4 违规 */
    CHECK(g_panics == 1, "线程 return 未被报告（panic 计数 %u）", (unsigned)g_panics);
    osal_thread_delete(th);             /* 违规线程已自我挂起，delete 同步回收 */

    /* 系统仍可用：另一个线程还能正常跑 */
    osal_sem_t alive;
    CHECK(osal_sem_create_static(&alive, "t7a", 0, 1, g_sem_mem[5]) == OSAL_OK, "sem create 失败");
    osal_thread_cfg_t cfg2 = { .name = "t7a", .fn = t7_alive, .arg = alive,
                               .stack_bytes = 64 * 1024, .prio = 3, .flags = 0 };
    osal_thread_t th2;
    CHECK(osal_thread_create_static(&th2, &cfg2, &g_stack[1], &g_tcb[5]) == OSAL_OK, "线程2 创建失败");
    CHECK(osal_sem_wait(alive, 1000000) == OSAL_OK, "返回后系统不可用（port 未兜住 return）");

    osal_thread_delete(th2);
    t_pass();
}

/* ═════════════════════ T8 名称不悬垂 ═════════════════════ */

static void t8_worker(void *arg) { osal_sem_post((osal_sem_t)arg); osal_thread_exit(); }

static void test_thread_name(void)
{
    t_begin("T8 名称不悬垂");

    osal_sem_t done;
    CHECK(osal_sem_create_static(&done, "t8", 0, 1, g_sem_mem[6]) == OSAL_OK, "sem create 失败");

    char name[32];
    (void)snprintf(name, sizeof(name), "%s", "sensor_poll");   /* V9-20：用有界拷贝替掉 strcpy */
    osal_thread_cfg_t cfg = { .name = name, .fn = t8_worker, .arg = done,
                              .stack_bytes = 64 * 1024, .prio = 4, .flags = 0 };
    osal_thread_t th;
    CHECK(osal_thread_create_static(&th, &cfg, &g_stack[2], &g_tcb[6]) == OSAL_OK, "线程创建失败");
    CHECK(osal_sem_wait(done, 1000000) == OSAL_OK, "线程未运行");

    /* 覆盖原字符串：若 port 只存指针，这里之后读到的就是垃圾 */
    memset(name, 'X', sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';

    const char *got = osal_thread_name(th);
    CHECK(strcmp(got, "sensor_poll") == 0, "名称悬垂：读回 \"%s\"", got);

    osal_thread_delete(th);
    t_pass();
}

/* ═════════════════════ T9 能力位与声明一致 ═════════════════════ */

static void test_capability_bits(void)
{
    t_begin("T9 能力位正确");

    uint32_t caps = osal_caps();

    /* 只要不是裸机，阻塞语义就必须有效；否则所有基于超时的接口都不可信 */
    CHECK((caps & OSAL_CAP_BLOCKING) != 0, "缺少 OSAL_CAP_BLOCKING");

    /* 声明无 ISR_API 时，osal_in_isr 在普通上下文必须返回 0 */
    if (!(caps & OSAL_CAP_ISR_API))
        CHECK(osal_in_isr() == 0, "未声明 ISR_API 却报告处于 ISR");

    /* 声明无 PRIO 时，prio_set 只记录、不得报错；声明有 PRIO 时调度必须真生效
       （真生效的验证放到板子上，native 此处只校验与声明不矛盾） */
    osal_thread_cfg_t cfg = { .name = "t9w", .fn = t1_worker, .arg = NULL,
                              .stack_bytes = 64 * 1024, .prio = 5, .flags = 0 };
    osal_sem_t done;
    CHECK(osal_sem_create_static(&done, "t9", 0, 1, g_sem_mem[7]) == OSAL_OK, "sem create 失败");
    cfg.arg = done;
    osal_thread_t th;
    CHECK(osal_thread_create_static(&th, &cfg, &g_stack[3], &g_tcb[7]) == OSAL_OK, "线程创建失败");
    CHECK(osal_sem_wait(done, 1000000) == OSAL_OK, "线程未运行");
    CHECK(osal_thread_prio_get(th) == 5, "优先级回读与创建参数不一致");
    osal_thread_delete(th);

    /* 版本号必须可读（非 0） */
    CHECK(osal_version() != 0, "osal_version 返回 0");

    t_pass();
}

/* ═════════════════════ T10 资源在预算内 ═════════════════════ */

static void t10_worker(void *arg) { osal_sem_post((osal_sem_t)arg); osal_thread_exit(); }

static void test_resource_budget(void)
{
    t_begin("T10 资源在预算内");

    /* 并发创建 4 个线程（架构建议常驻线程 <= 8），全部能跑能收 */
    osal_sem_t done;
    CHECK(osal_sem_create_static(&done, "t10", 0, 4, g_sem_mem[8]) == OSAL_OK, "sem create 失败");

    osal_thread_t th[4];
    osal_thread_cfg_t cfg = { .name = "t10w", .fn = t10_worker, .arg = done,
                              .stack_bytes = 64 * 1024, .prio = 6, .flags = 0 };
    for (int i = 0; i < 4; i++) {
        CHECK(osal_thread_create_static(&th[i], &cfg, &g_stack[i], &g_tcb[i]) == OSAL_OK,
              "第 %d 个线程创建失败", i);
    }
    for (int i = 0; i < 4; i++)
        CHECK(osal_sem_wait(done, 3000000) == OSAL_OK, "第 %d 个线程未完成", i);
    for (int i = 0; i < 4; i++)
        CHECK(osal_thread_delete(th[i]) == OSAL_OK, "第 %d 个线程删除失败", i);

    /* 删除后系统仍可用：再建一个、跑一次 */
    osal_sem_t again;
    CHECK(osal_sem_create_static(&again, "t10b", 0, 1, g_sem_mem[9]) == OSAL_OK, "sem recreate 失败");
    osal_thread_cfg_t cfg2 = { .name = "t10c", .fn = t10_worker, .arg = again,
                               .stack_bytes = 64 * 1024, .prio = 6, .flags = 0 };
    osal_thread_t last;
    CHECK(osal_thread_create_static(&last, &cfg2, &g_stack[0], &g_tcb[0]) == OSAL_OK, "线程复用创建失败");
    CHECK(osal_sem_wait(again, 1000000) == OSAL_OK, "线程复用后未运行");
    osal_thread_delete(last);

    t_pass();
}

/* ─────────────────────────── 额外：队列与事件（非 10 项，防止明显漏洞）─────────────────────────── */

static void test_queue_and_event_extra(void)
{
    t_begin("T11 队列与事件（附加）");

    osal_queue_t q;
    CHECK(osal_queue_create_static(&q, "t11q", sizeof(int), 4, g_big[1].w) == OSAL_OK, "队列创建失败");

    for (int i = 1; i <= 4; i++) {
        CHECK(osal_queue_put(q, &i, 0) == OSAL_OK, "第 %d 次入队失败", i);
    }
    CHECK(osal_queue_count(q) == 4, "队列计数不对");
    CHECK(osal_queue_put(q, &(int){5}, 0) == OSAL_E_BUSY, "满队列未返回 BUSY");

    int v = 0;
    CHECK(osal_queue_get(q, &v, 0) == OSAL_OK && v == 1, "出队顺序错（应 FIFO，得 %d）", v);
    CHECK(osal_queue_count(q) == 3, "出队后计数不对");

    osal_event_t e;
    CHECK(osal_event_create_static(&e, "t11e", g_event_mem[0]) == OSAL_OK, "事件创建失败");
    CHECK(osal_event_wait(e, 0x2, 0, 0, 10000) == 0, "空事件应超时返回 0");
    CHECK(osal_event_set(e, 0x6) == OSAL_OK, "set 失败");
    CHECK(osal_event_wait(e, 0x6, 1, 1, 0) == 0x6, "wait_all 未拿到全部位");
    CHECK(osal_event_wait(e, 0x6, 0, 0, 0) == 0, "clear_on_exit 未生效");

    t_pass();
}

/* ─────────────────────────── 附加：互斥量/超时边界（W1 / V6-2）─────────────────────────── */

static osal_mutex_t g_t12_mutex;
static osal_sem_t   g_t12_held;
static osal_sem_t   g_t12_released;

static void t12_holder(void *arg)
{
    (void)arg;
    (void)osal_mutex_lock(g_t12_mutex, OSAL_WAIT_FOREVER);
    osal_sem_post(g_t12_held);
    sleep_ms(50);                           /* 持锁 50ms，制造可观测的超时窗口 */
    osal_mutex_unlock(g_t12_mutex);
    osal_sem_post(g_t12_released);
    osal_thread_exit();
}

static void test_timeout_boundary(void)
{
    t_begin("T12 超时边界（mutex/queue/event）");

    /* ── 互斥量：另一线程持锁时，本线程带超时等待 → TIMEOUT，不挂死 ── */
    CHECK(osal_mutex_create_static(&g_t12_mutex, "t12m", g_mutex_mem[0]) == OSAL_OK,
          "mutex create 失败");
    CHECK(osal_sem_create_static(&g_t12_held, "t12h", 0, 1, g_sem_mem[10]) == OSAL_OK,
          "held sem create 失败");
    CHECK(osal_sem_create_static(&g_t12_released, "t12r", 0, 1, g_sem_mem[11]) == OSAL_OK,
          "released sem create 失败");

    osal_thread_cfg_t cfg = { .name = "t12h", .fn = t12_holder, .arg = NULL,
                              .stack_bytes = 64 * 1024, .prio = 7, .flags = 0 };
    osal_thread_t th;
    CHECK(osal_thread_create_static(&th, &cfg, &g_stack[0], &g_tcb[0]) == OSAL_OK,
          "holder 线程创建失败");
    CHECK(osal_sem_wait(g_t12_held, 1000000) == OSAL_OK, "holder 未持锁");

    uint64_t t0 = now_ms();
    int rc = osal_mutex_lock(g_t12_mutex, 10000);
    uint64_t el = now_ms() - t0;
    CHECK(rc == OSAL_E_TIMEOUT, "被持锁的 mutex 应超时，实得 %d", rc);
    CHECK(el >= 8 && el <= 200, "mutex 超时 10ms 实际 %lu ms", (unsigned long)el);

    CHECK(osal_mutex_lock(g_t12_mutex, 0) == OSAL_E_TIMEOUT, "trylock 应立即返回 TIMEOUT");

    /* 等 holder 释放后，本线程应能拿到锁 */
    CHECK(osal_sem_wait(g_t12_released, 1000000) == OSAL_OK, "holder 未释放");
    CHECK(osal_mutex_lock(g_t12_mutex, OSAL_WAIT_FOREVER) == OSAL_OK, "释放后 lock 失败");
    CHECK(osal_mutex_unlock(g_t12_mutex) == OSAL_OK, "unlock 失败");

    osal_thread_delete(th);
    CHECK(osal_mutex_delete(g_t12_mutex) == OSAL_OK, "mutex delete 失败");

    /* ── 队列：空队列带超时 get → TIMEOUT ── */
    osal_queue_t q;
    CHECK(osal_queue_create_static(&q, "t12q", sizeof(int), 2, g_big[2].w) == OSAL_OK,
          "queue create 失败");
    int v = 0;
    t0 = now_ms();
    CHECK(osal_queue_get(q, &v, 10000) == OSAL_E_TIMEOUT, "空队列 get 应超时");
    CHECK(now_ms() - t0 >= 8, "空队列 get 超时未生效");

    /* ── 事件：未置位带超时 wait → 0（不挂死） ── */
    osal_event_t e;
    CHECK(osal_event_create_static(&e, "t12e", g_event_mem[1]) == OSAL_OK, "event create 失败");
    CHECK(osal_event_wait(e, 0x2, 0, 0, 10000) == 0, "未置位事件应超时返回 0");

    t_pass();
}

/* ═════════════ T13 互斥量互斥性（非递归契约）═════════════ */

static osal_mutex_t g_t13_mutex;
static osal_sem_t   g_t13_done;
static volatile uint32_t g_t13_counter;

static void t13_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 5000; i++) {
        if (osal_mutex_lock(g_t13_mutex, OSAL_WAIT_FOREVER) != OSAL_OK) continue;
        g_t13_counter++;
        osal_mutex_unlock(g_t13_mutex);
    }
    osal_sem_post(g_t13_done);
    osal_thread_exit();
}

static void test_mutex_exclusion(void)
{
    t_begin("T13 互斥量互斥性（非递归契约）");

    CHECK(osal_mutex_create_static(&g_t13_mutex, "t13m", g_mutex_mem[1]) == OSAL_OK,
          "mutex create 失败");
    CHECK(osal_sem_create_static(&g_t13_done, "t13d", 0, 2, g_sem_mem[11]) == OSAL_OK,
          "sem create 失败");

    /* 顺序重入（非递归）：lock→unlock 两次无残留 */
    CHECK(osal_mutex_lock(g_t13_mutex, OSAL_WAIT_FOREVER) == OSAL_OK, "首次 lock 失败");
    CHECK(osal_mutex_unlock(g_t13_mutex) == OSAL_OK, "首次 unlock 失败");
    CHECK(osal_mutex_lock(g_t13_mutex, OSAL_WAIT_FOREVER) == OSAL_OK, "二次 lock 失败");
    CHECK(osal_mutex_unlock(g_t13_mutex) == OSAL_OK, "二次 unlock 失败");

    /* 并发互斥：两线程各 +5000，结果必须精确 10000 */
    g_t13_counter = 0;
    osal_thread_cfg_t cfg = { .name = "t13w", .fn = t13_worker, .arg = NULL,
                              .stack_bytes = 64 * 1024, .prio = 8, .flags = 0 };
    osal_thread_t a, b;
    CHECK(osal_thread_create_static(&a, &cfg, &g_stack[2], &g_tcb[2]) == OSAL_OK, "线程 a 创建失败");
    CHECK(osal_thread_create_static(&b, &cfg, &g_stack[3], &g_tcb[3]) == OSAL_OK, "线程 b 创建失败");

    CHECK(osal_sem_wait(g_t13_done, 10000000) == OSAL_OK, "线程 a 未完成");
    CHECK(osal_sem_wait(g_t13_done, 10000000) == OSAL_OK, "线程 b 未完成");
    CHECK(g_t13_counter == 10000u, "互斥计数错乱：%u != 10000", (unsigned)g_t13_counter);

    osal_thread_delete(a);
    osal_thread_delete(b);
    CHECK(osal_mutex_delete(g_t13_mutex) == OSAL_OK, "mutex delete 失败");

    t_pass();
}

/* ═════════════ T14 ISR 上下文拒绝（无 ISR 的 port SKIP）═════════════ */

static void test_isr_context_reject(void)
{
    t_begin("T14 ISR 上下文拒绝阻塞调用");

    if (!(osal_caps() & OSAL_CAP_ISR_API)) {
        t_skip("本 port 无 OSAL_CAP_ISR_API（native 无中断上下文）");
        return;
    }

    /* 任务上下文里 osal_in_isr 必须为 0，阻塞 API 不得误报 OSAL_E_PERM。
     * 真正的 ISR 内拒绝（锁/等待返回 OSAL_E_PERM / OSAL_E_STATE）需真实中断，
     * 属板级验证（V6-4 / R1 §8.1），单测无法制造中断上下文。 */
    CHECK(osal_in_isr() == 0, "任务上下文里 osal_in_isr 应为 0");

    osal_sem_t s;
    CHECK(osal_sem_create_static(&s, "t14", 0, 1, g_sem_mem[0]) == OSAL_OK, "sem create 失败");
    CHECK(osal_sem_wait(s, 0) == OSAL_E_TIMEOUT, "任务上下文 sem_wait(0) 应返回 TIMEOUT 而非 PERM");

    t_pass();
}

/* ═════════════ T15 优先级继承载体（能力位 + 互斥创建）═════════════ */

static void test_prio_inheritance_carrier(void)
{
    t_begin("T15 优先级继承载体");

    /* 本条只验"载体在"：能力位声明 + 能创建 + 能加解锁。
     * 真时序（持锁者被继承优先级后能否压过中优先级）在 T16 验 ——
     * 拆两条是因为载体在真抢占端和 native 端都能验，时序只能在真抢占端验，
     * 混在一条里会让 native 把整条 SKIP 掉，白丢一个能验的断言。 */
    CHECK((osal_caps() & OSAL_CAP_BLOCKING) != 0, "缺少 OSAL_CAP_BLOCKING");

    osal_mutex_t m;
    CHECK(osal_mutex_create_static(&m, "t15m", g_mutex_mem[0]) == OSAL_OK, "mutex create 失败");
    CHECK(osal_mutex_lock(m, OSAL_WAIT_FOREVER) == OSAL_OK, "lock 失败");
    CHECK(osal_mutex_unlock(m) == OSAL_OK, "unlock 失败");
    CHECK(osal_mutex_delete(m) == OSAL_OK, "delete 失败");

    t_pass();
}

/* ═════════════ T16 优先级反转时序（真抢占才跑）═════════════
 *
 * 经典三线程反例，用来证明"mutex 真带优先级继承"，而不是只挂了个 PI 的名字：
 *
 *   L(低) 拿到锁后**忙转** T16_HOLD_MS —— 必须忙转、不能睡。
 *          睡了就不占 CPU，M 抢不到它，反例根本不成立（这是这类测试最常见的写错法）。
 *   M(中) 纯忙转 T16_HOG_MS，不碰锁、不睡 —— 它只想抢 CPU。
 *   H(高) 等锁。锁在 L 手里，H 一阻塞就触发继承。
 *
 * 判据（两条都要过）：
 *   ① H 等锁 ≤ T16_PI_LIMIT_MS(350 ms)：继承生效时 L 被抬到 H 的优先级，
 *      压过 M，锁在 ≈ T16_HOLD_MS(150 ms) 内释放。
 *      继承失效时 L 停在低优先级被 M 饿住，要等 M 跑完，≈ 150+400 = 550 ms。
 *   ② M 的忙转跨度 ≥ T16_HOG_MS - 50：**防假通过**。
 *      若 M 压根没被调度起来（创建成功但没跑），H 会早早拿到锁，
 *      只看①会把"场景没建立"误判成"PI 生效"。这条把那种情况钉死。
 *
 * 环境要求：真抢占 + 真优先级。native 走 SCHED_OTHER（宁可声明无 PRIO 也不假装有），
 * 直接 SKIP；freertos_posix 有真内核（tick 里 vTaskSwitchContext），真跑。
 */
#define T16_L_PRIO        2u
#define T16_M_PRIO        7u
#define T16_H_PRIO       13u
#define T16_GATE_US       (5000ull * 1000ull)   /* 5 s：worker 等放行的上限 */

#define T16_HOLD_MS       150u    /* L 持锁忙转 */
#define T16_HOG_MS        400u    /* M 纯忙转 */
#define T16_PI_LIMIT_MS   350u    /* ①的判据，落在 150 与 550 中间 */

static osal_mutex_t g_t16_m;
static osal_sem_t   g_t16_gate;      /* 一次性放行三条线程，避免创建顺序影响场景 */
static osal_sem_t   g_t16_locked;    /* L → H：锁已被持有，可以来抢 */
static osal_sem_t   g_t16_go;        /* L → M：可以开始抢 CPU 了 */
static osal_sem_t   g_t16_hdone;     /* H → 主线程 */
static osal_sem_t   g_t16_mdone;     /* M → 主线程 */

static volatile uint64_t g_t16_t_locked;   /* L 拿到锁的时刻 */
static volatile uint64_t g_t16_t_got;      /* H 拿到锁的时刻 */
static volatile uint64_t g_t16_t_mstart;   /* M 开始忙转 */
static volatile uint64_t g_t16_t_mend;     /* M 忙转结束 */

/* 纯占用 CPU：不睡、不调用任何会让出的 API —— 这是让"被抢占"能发生的前提 */
static void t16_busy_ms(uint32_t ms)
{
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < ms) { /* spin */ }
}

static void t16_low(void *arg)
{
    (void)arg;
    if (osal_sem_wait(g_t16_gate, T16_GATE_US) != OSAL_OK) { osal_thread_exit(); return; }

    if (osal_mutex_lock(g_t16_m, OSAL_WAIT_FOREVER) == OSAL_OK) {
        g_t16_t_locked = now_ms();
        osal_sem_post(g_t16_locked);      /* 先放 H：它会阻塞在锁上，继承在此触发 */
        osal_sem_post(g_t16_go);          /* 再放 M：它想抢 CPU */
        t16_busy_ms(T16_HOLD_MS);
        osal_mutex_unlock(g_t16_m);
    }
    osal_thread_exit();
}

static void t16_high(void *arg)
{
    (void)arg;
    if (osal_sem_wait(g_t16_gate, T16_GATE_US) != OSAL_OK) { osal_thread_exit(); return; }

    if (osal_sem_wait(g_t16_locked, T16_GATE_US) == OSAL_OK) {
        if (osal_mutex_lock(g_t16_m, OSAL_WAIT_FOREVER) == OSAL_OK) {
            g_t16_t_got = now_ms();
            osal_mutex_unlock(g_t16_m);
        }
    }
    osal_sem_post(g_t16_hdone);
    osal_thread_exit();
}

static void t16_mid(void *arg)
{
    (void)arg;
    if (osal_sem_wait(g_t16_gate, T16_GATE_US) != OSAL_OK) { osal_thread_exit(); return; }

    if (osal_sem_wait(g_t16_go, T16_GATE_US) == OSAL_OK) {
        g_t16_t_mstart = now_ms();
        t16_busy_ms(T16_HOG_MS);
        g_t16_t_mend = now_ms();
    }
    osal_sem_post(g_t16_mdone);
    osal_thread_exit();
}

static void test_prio_inversion_timing(void)
{
    t_begin("T16 优先级反转（PI 时序）");

    if (!(osal_caps() & OSAL_CAP_PREEMPT) || !(osal_caps() & OSAL_CAP_PRIO)) {
        t_skip("本 port 无真抢占/优先级（native 走 SCHED_OTHER），PI 时序无从验证");
        return;
    }

    g_t16_t_locked = g_t16_t_got = g_t16_t_mstart = g_t16_t_mend = 0;

    CHECK(osal_mutex_create_static(&g_t16_m, "t16m", g_mutex_mem[2]) == OSAL_OK,
          "mutex create 失败");
    CHECK(osal_sem_create_static(&g_t16_gate,   "t16g", 0, 3, g_sem_mem[12]) == OSAL_OK,
          "gate sem 失败");
    CHECK(osal_sem_create_static(&g_t16_locked, "t16l", 0, 1, g_sem_mem[13]) == OSAL_OK,
          "locked sem 失败");
    CHECK(osal_sem_create_static(&g_t16_go,     "t16go", 0, 1, g_sem_mem[14]) == OSAL_OK,
          "go sem 失败");
    CHECK(osal_sem_create_static(&g_t16_hdone,  "t16h", 0, 1, g_sem_mem[15]) == OSAL_OK,
          "hdone sem 失败");
    CHECK(osal_sem_create_static(&g_t16_mdone,  "t16d", 0, 1, g_sem_mem[16]) == OSAL_OK,
          "mdone sem 失败");

    /* 三条线程都先卡在 gate 上：创建顺序、创建时的抢占都不影响脚本。
     * 放行后谁先跑由优先级决定，这才是要测的东西。 */
    osal_thread_cfg_t cfg_l = { .name = "t16L", .fn = t16_low,  .arg = NULL,
                                .stack_bytes = 64 * 1024, .prio = (uint8_t)T16_L_PRIO, .flags = 0 };
    osal_thread_cfg_t cfg_m = { .name = "t16M", .fn = t16_mid,  .arg = NULL,
                                .stack_bytes = 64 * 1024, .prio = (uint8_t)T16_M_PRIO, .flags = 0 };
    osal_thread_cfg_t cfg_h = { .name = "t16H", .fn = t16_high, .arg = NULL,
                                .stack_bytes = 64 * 1024, .prio = (uint8_t)T16_H_PRIO, .flags = 0 };
    osal_thread_t tl, tm, th;
    CHECK(osal_thread_create_static(&tl, &cfg_l, &g_stack[0], &g_tcb[0]) == OSAL_OK, "L 创建失败");
    CHECK(osal_thread_create_static(&tm, &cfg_m, &g_stack[1], &g_tcb[1]) == OSAL_OK, "M 创建失败");
    CHECK(osal_thread_create_static(&th, &cfg_h, &g_stack[2], &g_tcb[2]) == OSAL_OK, "H 创建失败");

    /* 三次 post：每次唤醒当前最高优先的等待者 → H 先跑（阻塞在锁上）→ M（阻塞在 go 上）→ L */
    for (int i = 0; i < 3; i++) (void)osal_sem_post(g_t16_gate);

    int rc_h = osal_sem_wait(g_t16_hdone, 10000000u);
    int rc_m = osal_sem_wait(g_t16_mdone, 10000000u);

    osal_thread_delete(tl);
    osal_thread_delete(tm);
    osal_thread_delete(th);
    (void)osal_mutex_delete(g_t16_m);

    CHECK(rc_h == OSAL_OK, "H 未在 10 s 内完成（rc=%d）", rc_h);
    CHECK(rc_m == OSAL_OK, "M 未在 10 s 内完成（rc=%d）", rc_m);
    CHECK(g_t16_t_got != 0, "H 报告完成却没记录到拿锁时刻");
    CHECK(g_t16_t_locked != 0 && g_t16_t_got >= g_t16_t_locked, "时间戳乱序");

    uint64_t wait_ms = g_t16_t_got - g_t16_t_locked;
    uint64_t hog_ms  = g_t16_t_mend - g_t16_t_mstart;

    printf("      [t16] L 持锁 %u ms 预算，M 忙转 %lu ms，H 等锁 %lu ms（阈值 %u ms）\n",
           (unsigned)T16_HOLD_MS, (unsigned long)hog_ms,
           (unsigned long)wait_ms, (unsigned)T16_PI_LIMIT_MS);

    CHECK(hog_ms + 50u >= (uint64_t)T16_HOG_MS,
          "M 忙转只有 %lu ms（应 ≈%u）：中优先级线程没被调度起来，场景未建立",
          (unsigned long)hog_ms, (unsigned)T16_HOG_MS);

    CHECK(wait_ms <= (uint64_t)T16_PI_LIMIT_MS,
          "H 等锁 %lu ms > %u ms：持锁者未被继承优先级，被中优先级饿住（PI 失效）",
          (unsigned long)wait_ms, (unsigned)T16_PI_LIMIT_MS);

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

/* 用法：eos_test [起始序号 1..16]
 * 单点复现用——只跑某一项，用于区分"该用自身有问题"还是"前面用例的残留导致的"。
 * 不传参数 = 全跑（ctest 就是这条路径）。 */
int main(int argc, char **argv)
{
    printf("=== OSAL 端口一致性用例 ===\n");
    printf("port caps: 0x%08X%s%s%s%s%s%s\n",
           osal_caps(),
           (osal_caps() & OSAL_CAP_PREEMPT)  ? " PREEMPT"  : "",
           (osal_caps() & OSAL_CAP_PRIO)     ? " PRIO"     : "",
           (osal_caps() & OSAL_CAP_BLOCKING) ? " BLOCKING" : "",
           (osal_caps() & OSAL_CAP_ISR_API)  ? " ISR_API"  : "",
           (osal_caps() & OSAL_CAP_TIMER)    ? " TIMER"    : "",
           (osal_caps() & OSAL_CAP_STAT)     ? " STAT"     : "");
    printf("version: %u, OSAL_PRIO_MAX: %u\n\n",
           (unsigned)osal_version(), (unsigned)OSAL_PRIO_MAX);

    if (osal_init() != OSAL_OK) {
        printf("osal_init 失败\n");
        return 1;
    }

    int from = (argc > 1) ? atoi(argv[1]) : 1;
    if (from > 1) printf("（从第 %d 项开始：前面的用例被跳过，状态可能与全跑不同）\n\n", from);

    if (from <= 1)  test_priority_mapping();
    if (from <= 2)  test_stack_unit();
    if (from <= 3)  test_timeout_accuracy();
    if (from <= 4)  test_crit_nesting();
    if (from <= 5)  test_isr_wakeup();
    if (from <= 6)  test_mpool_no_heap();
    if (from <= 7)  test_thread_return_guard();
    if (from <= 8)  test_thread_name();
    if (from <= 9)  test_capability_bits();
    if (from <= 10) test_resource_budget();
    if (from <= 11) test_queue_and_event_extra();
    if (from <= 12) test_timeout_boundary();
    if (from <= 13) test_mutex_exclusion();
    if (from <= 14) test_isr_context_reject();
    if (from <= 15) test_prio_inheritance_carrier();
    if (from <= 16) test_prio_inversion_timing();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d   SKIP %d\n", g_pass, g_fail, g_skip);
    printf("─────────────────────────────\n");

    return (g_fail == 0) ? 0 : 1;
}
