/*
 * test_flash_ll.c —— Flash LL 一致性断言（V0.6 / D-V6-06）
 *
 * 同一份断言，host 与目标 LL 各跑一遍（门禁 15：只写 host 就宣称"驱动完成"不算数）。
 * 本用例只测 LL 的介质原语：read / write / erase / size / erase_size 与 NOR 约束。
 * HDI 事务层（分区窗口、故障注入）在 tests/hdf/test_hdf_flash.c 里测。
 *
 * 目标侧（stm32f4 flash LL）尚未编写（D-V6-02，交项目负责人），本用例当前跑 host。
 */

#include <stdio.h>
#include <string.h>

#include "hdf_internal.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }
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

static const flash_ll_ops_t *g_ll;
static void *g_hw;

static int bind_ll(void)
{
    if (hdf_bring_host_flash() != HDF_OK) return HDF_E_STATE;
    g_ll = hdf_flash_ll_get(&g_hw);
    return (g_ll != NULL) ? HDF_OK : HDF_E_NODEV;
}

/* ═════════════ T1 几何 ═════════════ */

static void test_geometry(void)
{
    t_begin("T1 LL 几何（size / erase_size / 新片 0xFF）");

    hdf_host_flash_reset();
    CHECK(bind_ll() == HDF_OK, "绑定 LL 失败");

    CHECK(g_ll->size(g_hw) == 57344u, "size 应为 57344");
    CHECK(g_ll->erase_size(g_hw) == 256u, "erase_size 应为 256");

    uint8_t b[3];
    CHECK(g_ll->read(g_hw, 0, b, sizeof(b)) == HDF_OK, "新片读失败");
    for (int i = 0; i < 3; i++)
        CHECK(b[i] == 0xFF, "新片第 %d 字节应为 0xFF", i);

    t_pass();
}

/* ═════════════ T2 NOR 写约束 ═════════════ */

static void test_nor_write(void)
{
    t_begin("T2 NOR 写约束");

    hdf_host_flash_reset();
    CHECK(bind_ll() == HDF_OK, "绑定 LL 失败");

    const uint8_t v1[2] = { 0xAB, 0x55 };
    CHECK(g_ll->write(g_hw, 0, v1, sizeof(v1)) == HDF_OK, "首次写失败");
    CHECK(hdf_host_flash_peek(0) == 0xAB && hdf_host_flash_peek(1) == 0x55, "写后回读不符");

    const uint8_t v2 = 0x03;
    CHECK(g_ll->write(g_hw, 0, &v2, 1) == HDF_OK, "合法 1→0 写失败");
    CHECK(hdf_host_flash_peek(0) == 0x03, "写后应变为 0x03");

    const uint8_t v3 = 0xFF;
    CHECK(g_ll->write(g_hw, 0, &v3, 1) == HDF_E_STATE, "未擦除就写 1 竟然成功");

    t_pass();
}

/* ═════════════ T3 擦除与越界 ═════════════ */

static void test_erase_and_bounds(void)
{
    t_begin("T3 擦除与越界");

    hdf_host_flash_reset();
    CHECK(bind_ll() == HDF_OK, "绑定 LL 失败");

    const uint8_t v = 0x00;
    CHECK(g_ll->write(g_hw, 0, &v, 1) == HDF_OK, "写脏失败");
    CHECK(g_ll->erase(g_hw, 0, 256) == HDF_OK, "整扇区擦除失败");
    CHECK(hdf_host_flash_peek(0) == 0xFF, "擦除后应为 0xFF");

    CHECK(g_ll->erase(g_hw, 1, 256) == HDF_E_INVAL, "非对齐擦除竟然成功");
    CHECK(g_ll->erase(g_hw, 0, 100) == HDF_E_INVAL, "非扇区整数倍擦除竟然成功");

    uint8_t b;
    CHECK(g_ll->read(g_hw, 57344u, &b, 1) == HDF_E_INVAL, "越界读竟然成功");
    CHECK(g_ll->write(g_hw, 57344u, &b, 1) == HDF_E_INVAL, "越界写竟然成功");
    CHECK(g_ll->read(g_hw, 0, NULL, 1) == HDF_E_INVAL, "空缓冲读竟然成功");

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== Flash LL 一致性断言（V0.6 / D-V6-06）===\n");

    test_geometry();
    test_nor_write();
    test_erase_and_bounds();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
