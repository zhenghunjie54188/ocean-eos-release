/*
 * test_kv.c —— kv 组件验证
 *
 * 重点：断电安全。用 host flash 的失败注入模拟"擦到一半掉电"，
 * 断言**旧页仍然可读**——这是双页 A/B 存在的唯一理由。
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "kv.h"
#include "driver_framework.h"
#include "hdf_internal.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }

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

/* ─────────── 板级：一个 storage 角色 ─────────── */

static const hdf_device_desc_t desc_flash = {
    .path = "/dev/flash0", .driver = "flash", .role = "storage.main",
    .init_level = HDF_INIT_STORAGE, .config = NULL,
};

static int setup_hdf(uint8_t with_device)
{
    hdf_registry_reset();
    if (!with_device) return HDF_OK;

    if (hdf_driver_register(&hdf_driver_flash) != HDF_OK) return HDF_E_STATE;
    if (hdf_device_register(&desc_flash) != HDF_OK) return HDF_E_STATE;
    return hdf_init();
}

/* 模拟重启：清掉 kv 的内存状态，重新挂载（Flash 内容保留） */
static int reboot(void)
{
    kv_reset();
    return kv_init();
}

/* ═════════════ K1 首次挂载 ═════════════ */

static void test_fresh_mount(void)
{
    t_begin("K1 全新设备首次挂载");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();          /* 全 0xFF，等同于新片 */

    CHECK(kv_init() == KV_E_CRC, "空 Flash 应返回 KV_E_CRC（不是致命错误）");
    CHECK(kv_count() == 0, "空 Flash 条目数应为 0");

    t_pass();
}

/* ═════════════ K2 写入后重启仍可读 ═════════════ */

static void test_persist(void)
{
    t_begin("K2 提交后重启仍可读");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();

    CHECK(kv_set_u32("net.port", 8883) == KV_OK, "set u32 失败");
    CHECK(kv_set_str("ota.url", "https://a.example") == KV_OK, "set str 失败");
    CHECK(kv_commit() == KV_OK, "commit 失败");

    CHECK(reboot() == KV_OK, "重启挂载失败");

    uint32_t v = 0;
    CHECK(kv_get_u32("net.port", &v) == KV_OK && v == 8883,
          "重启后 u32 读回 %u", (unsigned)v);

    char buf[48] = {0};
    CHECK(kv_get_str("ota.url", buf, sizeof(buf)) == KV_OK, "重启后 str 读取失败");
    CHECK(strcmp(buf, "https://a.example") == 0, "重启后 str 内容为 %s", buf);

    t_pass();
}

/* ═════════════ K3 A/B 轮换 ═════════════ */

static void test_ab_rotation(void)
{
    t_begin("K3 A/B 页轮换与代数递增");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();

    CHECK(kv_set_u32("k", 1) == KV_OK, "set 失败");
    CHECK(kv_commit() == KV_OK, "commit 1 失败");
    uint32_t p1 = kv_active_page();
    uint32_t g1 = kv_generation();

    CHECK(kv_set_u32("k", 2) == KV_OK, "set 2 失败");
    CHECK(kv_commit() == KV_OK, "commit 2 失败");
    uint32_t p2 = kv_active_page();
    uint32_t g2 = kv_generation();

    CHECK(p1 != p2, "两次提交应写入不同页（A/B 轮换），实际都写了 %u", (unsigned)p1);
    CHECK(g2 == g1 + 1u, "代数应递增：%u → %u", (unsigned)g1, (unsigned)g2);

    /* 再提交一次应回到第一页 */
    CHECK(kv_set_u32("k", 3) == KV_OK, "set 3 失败");
    CHECK(kv_commit() == KV_OK, "commit 3 失败");
    CHECK(kv_active_page() == p1, "第三次提交应回到页 %u", (unsigned)p1);

    t_pass();
}

/* ═════════════ K4 掉电模拟 ═════════════ */

static void test_power_loss(void)
{
    t_begin("K4 提交中途失败：旧页仍有效");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();

    CHECK(kv_set_u32("safe.key", 111) == KV_OK, "首次 set 失败");
    CHECK(kv_commit() == KV_OK, "首次 commit 失败");

    /* 改一个新值，然后在提交时注入失败（模拟擦除或写入时掉电） */
    CHECK(kv_set_u32("safe.key", 222) == KV_OK, "第二次 set 失败");
    hdf_flash_fail_next(1);
    CHECK(kv_commit() == KV_E_IO, "注入失败后 commit 应返回 KV_E_IO");

    /* 关键断言：旧值必须还在 */
    CHECK(reboot() == KV_OK, "掉电后重启挂载失败");
    uint32_t v = 0;
    CHECK(kv_get_u32("safe.key", &v) == KV_OK, "旧页数据丢失");
    CHECK(v == 111, "掉电后应读到旧值 111，实为 %u", (unsigned)v);

    t_pass();
}

/* ═════════════ K5 两页都坏 ═════════════ */

static void test_both_pages_bad(void)
{
    t_begin("K5 两页被擦：回到空配置");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();
    CHECK(kv_set_u32("x", 1) == KV_OK, "set 失败");
    CHECK(kv_commit() == KV_OK, "commit 失败");

    CHECK(kv_erase_all() == KV_OK, "擦除失败");
    CHECK(reboot() == KV_E_CRC, "两页擦除后应返回 KV_E_CRC");
    CHECK(kv_count() == 0, "擦除后条目数应为 0");

    /* 空配置仍可用：写默认值再提交 */
    CHECK(kv_set_u32("x", 9) == KV_OK, "空配置下 set 失败");
    CHECK(kv_commit() == KV_OK, "空配置下 commit 失败");
    CHECK(reboot() == KV_OK, "重新挂载失败");

    t_pass();
}

/* ═════════════ K6 删除 ═════════════ */

static void test_delete(void)
{
    t_begin("K6 删除键");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();

    CHECK(kv_set_u32("a", 1) == KV_OK, "set a 失败");
    CHECK(kv_set_u32("b", 2) == KV_OK, "set b 失败");
    CHECK(kv_del("a") == KV_OK, "删除 a 失败");
    CHECK(kv_del("a") == KV_E_NOENT, "重复删除应返回 NOENT");
    CHECK(kv_count() == 1, "删除后条目数应为 1");

    CHECK(kv_commit() == KV_OK, "commit 失败");
    CHECK(reboot() == KV_OK, "重启失败");

    uint32_t v = 0;
    CHECK(kv_get_u32("a", &v) == KV_E_NOENT, "已删除的键仍能读到");
    CHECK(kv_get_u32("b", &v) == KV_OK && v == 2, "未删除的键读不到");

    t_pass();
}

/* ═════════════ K7 字符串截断 ═════════════ */

static void test_string_truncate(void)
{
    t_begin("K7 字符串按缓冲长度截断");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();

    CHECK(kv_set_str("s", "0123456789") == KV_OK, "set str 失败");

    char small[5] = {0};
    CHECK(kv_get_str("s", small, sizeof(small)) == KV_OK, "get str 失败");
    CHECK(strlen(small) == 4, "应按 len-1 截断，实得 %u 字节", (unsigned)strlen(small));
    CHECK(strcmp(small, "0123") == 0, "截断内容错：%s", small);

    /* 值超过 KV_VAL_MAX 必须拒绝，而不是悄悄截断 */
    char big[KV_VAL_MAX + 8];
    memset(big, 'A', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    CHECK(kv_set_str("big", big) == KV_E_NOSPACE, "超长值未被拒绝");

    t_pass();
}

/* ═════════════ K8 条目满 ═════════════ */

static void test_full_table(void)
{
    t_begin("K8 条目数上限");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();

    char key[16];
    for (uint32_t i = 0; i < KV_MAX_ENTRIES; i++) {
        snprintf(key, sizeof(key), "k%u", (unsigned)i);
        CHECK(kv_set_u32(key, i) == KV_OK, "第 %u 条写入失败", (unsigned)i);
    }

    int rc = kv_set_u32("overflow", 1);
    CHECK(rc == KV_E_NOSPACE, "超出条目上限应返回 KV_E_NOSPACE，实得 %d", rc);

    /* 已存在的键仍可更新（不占新条目） */
    CHECK(kv_set_u32("k0", 999) == KV_OK, "更新已有键失败");

    t_pass();
}

/* ═════════════ K9 类型不符 ═════════════ */

static void test_type_mismatch(void)
{
    t_begin("K9 类型不符与非法参数");

    CHECK(setup_hdf(1) == HDF_OK, "HDF 初始化失败");
    hdf_host_flash_reset(); hdf_flash_fault_reset();
    (void)kv_init();

    CHECK(kv_set_str("s", "abc") == KV_OK, "set str 失败");

    uint32_t v = 0;
    CHECK(kv_get_u32("s", &v) == KV_E_ARG, "以 u32 读字符串应返回 KV_E_ARG");
    CHECK(kv_get_u32("missing", &v) == KV_E_NOENT, "读不存在的键应返回 KV_E_NOENT");

    CHECK(kv_set_u32(NULL, 1) == KV_E_ARG, "NULL key 未拒绝");
    CHECK(kv_set_u32("", 1) == KV_E_ARG, "空 key 未拒绝");

    char toolong[KV_KEY_MAX + 4];
    memset(toolong, 'k', sizeof(toolong) - 1);
    toolong[sizeof(toolong) - 1] = '\0';
    CHECK(kv_set_u32(toolong, 1) == KV_E_ARG, "超长 key 未拒绝");

    t_pass();
}

/* ═════════════ K10 无 storage 角色 ═════════════ */

static void test_no_device(void)
{
    t_begin("K10 无 storage 角色");

    kv_reset();
    CHECK(setup_hdf(0) == HDF_OK, "HDF 初始化失败");
    CHECK(kv_init() == KV_E_NODEV, "缺少 storage.main 时应返回 KV_E_NODEV");
    CHECK(kv_commit() == KV_E_NODEV, "未挂载时 commit 应返回 KV_E_NODEV");

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== kv 组件验证 ===\n");
    printf("MAX_ENTRIES=%u  KEY_MAX=%u  VAL_MAX=%u\n\n",
           (unsigned)KV_MAX_ENTRIES, (unsigned)KV_KEY_MAX, (unsigned)KV_VAL_MAX);

    test_fresh_mount();
    test_persist();
    test_ab_rotation();
    test_power_loss();
    test_both_pages_bad();
    test_delete();
    test_string_truncate();
    test_full_table();
    test_type_mismatch();
    test_no_device();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
