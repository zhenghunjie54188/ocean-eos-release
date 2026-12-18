/*
 * test_ota.c —— 组件 ota 验证（V0.2 / W4）
 *
 * 报告 §6 W4 的两条硬指标：
 *   升级成功 1 例 → 版本变化 + 读回镜像逐字节一致（T2）
 *   回滚 1 例     → 未确认就重启，第二次启动回到旧版本（T4）
 *
 * 回滚用例的关键点：**不调用 ota_confirm()**，直接 ota_reset + ota_init + ota_boot，
 * 模拟"新固件起不来、看门狗把机器重启了"。如果这里没回滚，
 * 说明 attempts 记账或槽状态机有洞——这是上板后最难查的一类故障。
 *
 * 集成用例（T10）走 fs → ota 的包源回调，验证"组件之间不互相 include、
 * 靠回调解耦"这条设计真的能跑通。
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "driver_framework.h"
#include "hdf_internal.h"
#include "ota.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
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

/* ─────────────────────────── 准备 ─────────────────────────── */

static const hdf_device_desc_t g_desc_flash = {
    .path = "/dev/flash0", .driver = "flash", .role = "storage.main",
    .init_level = HDF_INIT_STORAGE,
};

static int prepare_clean(void)
{
    hdf_registry_reset();
    hdf_bus_reset();
    hdf_host_flash_reset();
    hdf_flash_fault_reset();
    ota_reset();
    fs_reset();

    int rc = hdf_driver_register(&hdf_driver_flash);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc_flash)) != HDF_OK) return rc;
    if ((rc = hdf_init()) != HDF_OK) return rc;
    return ota_init();
}

/* 只重新挂载（模拟重启），不动 Flash */
static int remount(void)
{
    ota_reset();
    return ota_init();
}

static uint8_t g_img[200];

static void fill_img(uint8_t seed)
{
    for (size_t i = 0; i < sizeof(g_img); i++) g_img[i] = (uint8_t)(seed + i);
}

static int flash_upgrade(uint32_t version, uint8_t seed)
{
    fill_img(seed);
    int rc = ota_begin(version, sizeof(g_img));
    if (rc != OTA_OK) return rc;
    if ((rc = ota_write(g_img, sizeof(g_img))) != OTA_OK) return rc;
    return ota_finish();
}

/* 完成一次"可启动"的升级：finish → boot(TRIAL) → confirm */
static int full_upgrade(uint32_t version, uint8_t seed)
{
    int rc = flash_upgrade(version, seed);
    if (rc != OTA_OK) return rc;
    if (ota_boot() != OTA_BOOT_TRIAL) return OTA_E_STATE;
    return ota_confirm();
}

/* ─────────────────────────── 用例 ─────────────────────────── */

static void test_blank(void)
{
    t_begin("T1 空设备：无槽可启动");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "空设备应返回 E_NOSLOT");
    CHECK(ota_active_slot() == -1, "空设备不该有活动槽");
    CHECK(ota_version() == 0u, "空设备版本应为 0");

    t_pass();
}

static void test_first_upgrade(void)
{
    t_begin("T2 首次升级成功（W4 验收 1/2）");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");
    CHECK(full_upgrade(1u, 0x10u) == OTA_OK, "首次升级失败");

    CHECK(ota_active_slot() == (int)OTA_SLOT_A, "首次升级应落在槽 A，实际 %d",
          ota_active_slot());
    CHECK(ota_version() == 1u, "版本应为 1，实为 %u", (unsigned)ota_version());
    CHECK(ota_image_size() == sizeof(g_img), "镜像大小不对");

    uint8_t out[sizeof(g_img)];
    CHECK(ota_read(out, sizeof(out), 0u) == OTA_OK, "读镜像失败");
    CHECK(memcmp(out, g_img, sizeof(g_img)) == 0, "镜像内容与写入不一致");

    t_pass();
}

static void test_second_upgrade(void)
{
    t_begin("T3 二次升级换槽");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");
    CHECK(full_upgrade(1u, 0x20u) == OTA_OK, "v1 升级失败");
    CHECK(full_upgrade(2u, 0x30u) == OTA_OK, "v2 升级失败");

    CHECK(ota_active_slot() == (int)OTA_SLOT_B, "v2 应落在槽 B，实际 %d",
          ota_active_slot());
    CHECK(ota_version() == 2u, "版本应为 2，实为 %u", (unsigned)ota_version());

    uint8_t out[sizeof(g_img)];
    CHECK(ota_read(out, sizeof(out), 0u) == OTA_OK, "读镜像失败");
    CHECK(out[0] == (uint8_t)(0x30), "镜像未切换到 v2：首字节 0x%02X", out[0]);

    t_pass();
}

static void test_rollback(void)
{
    t_begin("T4 回滚：未确认就重启（W4 验收 2/2）");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");
    CHECK(full_upgrade(1u, 0x40u) == OTA_OK, "v1 升级失败");
    CHECK(full_upgrade(2u, 0x50u) == OTA_OK, "v2 升级失败");
    CHECK(ota_version() == 2u, "前置：应为 v2");

    /* v3 写进去，但只走到"试运行"这一步 */
    CHECK(flash_upgrade(3u, 0x60u) == OTA_OK, "v3 写入失败");
    CHECK(ota_boot() == OTA_BOOT_TRIAL, "应为试运行");
    CHECK(ota_version() == 3u, "试运行时应跑 v3，实为 %u", (unsigned)ota_version());

    /* 不 confirm，直接"重启" */
    int rc = remount();
    CHECK(rc == OTA_OK, "重挂载失败：%d", rc);

    int boot = ota_boot();
    CHECK(boot == OTA_BOOT_ROLLBACK, "未确认重启应回滚，实际 %d", boot);

    CHECK(ota_version() == 2u, "回滚后应回到 v2，实为 %u", (unsigned)ota_version());
    CHECK(ota_active_slot() == (int)OTA_SLOT_B, "回滚后活动槽应为 B");

    uint8_t out[sizeof(g_img)];
    CHECK(ota_read(out, sizeof(out), 0u) == OTA_OK, "读镜像失败");
    CHECK(out[0] == (uint8_t)0x50, "回滚后镜像不是 v2：首字节 0x%02X", out[0]);

    /* 再启动一次：不该反复报回滚 */
    CHECK(remount() == OTA_OK, "二次重挂载失败");
    CHECK(ota_boot() == OTA_BOOT_ACTIVE, "回滚后下一次启动应为正常");

    t_pass();
}

static void test_version_guard(void)
{
    t_begin("T5 版本必须递增");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");
    CHECK(full_upgrade(5u, 0x70u) == OTA_OK, "v5 升级失败");

    CHECK(ota_begin(5u, sizeof(g_img)) == OTA_E_STATE, "同版本未拦住");
    CHECK(ota_begin(4u, sizeof(g_img)) == OTA_E_STATE, "降级未拦住");
    CHECK(ota_begin(6u, sizeof(g_img)) == OTA_OK, "更高版本应允许");

    t_pass();
}

static void test_size_guard(void)
{
    t_begin("T6 容量与长度边界");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");

    CHECK(ota_begin(1u, 0u) == OTA_E_NOSPACE, "零长度未拦住");
    CHECK(ota_begin(1u, OTA_MAX_IMAGE + 1u) == OTA_E_NOSPACE, "超槽容量未拦住");
    CHECK(ota_begin(0u, 100u) == OTA_E_ARG, "版本 0 未拦住");

    CHECK(ota_begin(1u, 100u) == OTA_OK, "正常 begin 失败");
    static uint8_t buf[101];
    CHECK(ota_write(buf, 101) == OTA_E_NOSPACE, "写入超出声明长度未拦住");

    t_pass();
}

static void test_state_guard(void)
{
    t_begin("T7 调用顺序保护");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");

    uint8_t buf[4] = { 0 };
    CHECK(ota_write(buf, sizeof(buf)) == OTA_E_STATE, "未 begin 就 write 未拦住");
    CHECK(ota_finish() == OTA_E_STATE, "未 begin 就 finish 未拦住");

    CHECK(ota_begin(1u, 10u) == OTA_OK, "begin 失败");
    CHECK(ota_finish() == OTA_E_STATE, "长度不足就 finish 未拦住");
    CHECK(ota_write(buf, sizeof(buf)) == OTA_OK, "写失败");

    t_pass();
}

static void test_read_guard(void)
{
    t_begin("T8 读镜像的越界保护");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");
    CHECK(full_upgrade(1u, 0x80u) == OTA_OK, "升级失败");

    uint8_t out[16];
    CHECK(ota_read(out, 0u, 0u) == OTA_OK, "零长度读应成功");
    CHECK(ota_read(out, sizeof(out), sizeof(g_img) - 4u) == OTA_E_ARG, "越过末尾未拦住");
    CHECK(ota_read(out, sizeof(out), sizeof(g_img) + 100u) == OTA_E_ARG, "远越界未拦住");
    CHECK(ota_read(NULL, 4u, 0u) == OTA_E_ARG, "NULL 缓冲未拦住");

    t_pass();
}

/* ─────────────────────────── 与 fs 的集成 ─────────────────────────── */

typedef struct {
    const char *name;
} fs_src_ctx_t;

/* 把 fs 的"按偏移读"包成 ota 的包源回调 —— 两个组件互不 include */
static int fs_source(void *ctx, uint32_t off, void *buf, size_t len)
{
    fs_src_ctx_t *c = (fs_src_ctx_t *)ctx;
    int fd = fs_open(c->name, FS_O_READ);
    if (fd < 0) return -1;

    if (fs_seek(fd, off) != FS_OK) {
        (void)fs_close(fd);
        return -1;
    }

    size_t got = 0;
    int rc = fs_read(fd, buf, len, &got);
    (void)fs_close(fd);

    if (rc != FS_OK) return -1;
    return (int)got;
}

static void test_upgrade_from_fs(void)
{
    t_begin("T9 从 fs 取包升级（跨组件集成）");

    CHECK(prepare_clean() == OTA_E_NOSLOT, "前置失败");
    CHECK(fs_init() == FS_E_CRC, "fs 空盘挂载应返回 E_CRC");
    CHECK(fs_format() == FS_OK, "fs format 失败");

    /* 把"固件包"当普通文件写进文件系统 */
    fill_img(0xA0u);
    int fd = fs_open("fw.bin", FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC);
    CHECK(fd >= 0, "创建 fw.bin 失败");
    CHECK(fs_write(fd, g_img, sizeof(g_img)) == FS_OK, "写 fw.bin 失败");
    (void)fs_close(fd);
    CHECK(fs_commit() == FS_OK, "fs commit 失败");

    fs_src_ctx_t ctx = { .name = "fw.bin" };
    CHECK(ota_upgrade_from_source(fs_source, &ctx, 7u, sizeof(g_img)) == OTA_OK,
          "从 fs 升级失败");

    CHECK(ota_boot() == OTA_BOOT_TRIAL, "应为试运行");
    CHECK(ota_confirm() == OTA_OK, "确认失败");
    CHECK(ota_version() == 7u, "版本应为 7");

    uint8_t out[sizeof(g_img)];
    CHECK(ota_read(out, sizeof(out), 0u) == OTA_OK, "读镜像失败");
    CHECK(memcmp(out, g_img, sizeof(g_img)) == 0, "从 fs 升级后镜像不一致");

    t_pass();
}

int main(void)
{
    printf("=== 组件 ota 验证（A/B + 试运行 + 回滚）===\n");
    printf("分区：槽 A 16K@16K / 槽 B 16K@32K / meta 4K@48K\n\n");

    test_blank();
    test_first_upgrade();
    test_second_upgrade();
    test_rollback();
    test_version_guard();
    test_size_guard();
    test_state_guard();
    test_read_guard();
    test_upgrade_from_fs();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
