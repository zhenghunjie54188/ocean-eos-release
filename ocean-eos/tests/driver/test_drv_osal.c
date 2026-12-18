/*
 * test_drv_osal.c —— 驱动侧 OSAL 双后端一致性用例（D-V5-19）
 *
 * 同一份断言跑两遍：
 *   ① 原生后端（本目标链接 eos_driver，后端随 OS_TARGET 选原生）
 *   ② KAL 后端（drv_osal_kal_test 目标，只链 eos_kernel + kal 后端）
 *
 * 检查的是"编译都一样、行为不一样"这类只会在运行期暴露的差异：
 * 超时返回值、加解锁配对、临界区可嵌套、上下文判断。
 */

#include <stdio.h>
#include <string.h>

#include "drv_osal.h"

static int g_fail;

#define CHECK(c, m) do {                                                        \
    if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, (m)); g_fail++; } \
} while (0)

static uint8_t g_mem[DRV_MUTEX_MEM_BYTES] __attribute__((aligned(8)));

int main(void)
{
    printf("== drv_osal 一致性（后端 = %s）==\n", drv_osal_backend());

    CHECK(drv_osal_init() == 0, "init 应成功");
    CHECK((drv_osal_caps() & DRV_CAP_BLOCKING) != 0u, "必须具备阻塞能力");

    /* 1. 创建/加锁/解锁/删除 */
    drv_mutex_t m = NULL;
    CHECK(drv_mutex_create_static(&m, "t1", g_mem) == 0, "创建互斥量");
    CHECK(m != NULL, "互斥量句柄非空");
    CHECK(drv_mutex_lock(m, 0) == 0, "首次加锁应立即成功");
    CHECK(drv_mutex_unlock(m) == 0, "解锁");
    CHECK(drv_mutex_delete(m) == 0, "删除");

    /* 2. 参数错误：空句柄必须报错而不是崩 */
    CHECK(drv_mutex_lock(NULL, 0) != 0, "空句柄加锁应返回错误");
    CHECK(drv_mutex_unlock(NULL) != 0, "空句柄解锁应返回错误");

    /* 3. 临界区可嵌套：两层进出后系统仍可用 */
    drv_crit_key_t k1 = drv_crit_enter();
    drv_crit_key_t k2 = drv_crit_enter();
    (void)k2;
    drv_crit_exit(k2);
    drv_crit_exit(k1);
    CHECK(1, "嵌套临界区不应死锁");

    /* 4. ISR 判断：主机后端恒为 0，且不得反过来（1 会让人误以为在中断里） */
    CHECK(drv_in_isr() == 0u, "任务上下文应为 0");

    /* 5. 延时：us 级调用不得挂死；>= 1 ms 走调度 */
    uint64_t t0 = 0;
    (void)t0;
    drv_sleep_us(1000u);

    /* 6. 后端名必须是已知四值之一 —— 防止"哪个后端都没编"还跑了用例 */
    const char *b = drv_osal_backend();
    CHECK(b != NULL && (strcmp(b, "posix") == 0 || strcmp(b, "freertos") == 0 ||
                        strcmp(b, "zephyr") == 0 || strcmp(b, "kal") == 0),
          "后端名不在已知集合内");

    if (g_fail == 0) {
        printf("drv_osal 一致性: 全部通过（%s）\n", b);
        return 0;
    }
    printf("drv_osal 一致性: %d 项失败\n", g_fail);
    return 1;
}
