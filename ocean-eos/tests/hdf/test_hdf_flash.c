/*
 * test_hdf_flash.c —— Flash HDI 链路验证（V0.6 / D-V6-06）
 *
 * 要证明的一件事：
 *   flash 归位四层后（HDI → flash_core → flash_ll_ops_t → host_flash_ll），
 *   器件级 ops 的语义与"直连 HDI"时完全一致：越界/扇区对齐校验、NOR 1→0 约束、
 *   故障注入（fail_next / torn）都由 adapter 层统一兜住，任何 flash LL 自动获得。
 *
 * 与 tests/driver/test_flash_ll.c 的分工：
 *   那个测 LL 介质原语（NOR 数组读写擦），这个测 HDI 事务层（分区窗口 + 注入）。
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

/* ─────────────────────────── 板级描述 ─────────────────────────── */

static const hdf_device_desc_t g_desc_flash = {
    .path = "/dev/flash0", .driver = "flash", .role = "storage.main",
    .init_level = HDF_INIT_STORAGE, .config = NULL,
};

static int prepare(void)
{
    hdf_registry_reset();
    hdf_bring_host_flash();
    hdf_host_flash_reset();      /* 介质清 0xFF（新片） */
    hdf_flash_fault_reset();     /* 注入计数清零 */

    int rc = hdf_driver_register(&hdf_driver_flash);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc_flash)) != HDF_OK) return rc;
    return hdf_init();
}

static const flash_ops_t *flash_of(void)
{
    hdf_device_t dev = hdf_device_get_role("storage.main");
    if (dev == NULL) return NULL;
    const flash_ops_t *ops = HDF_SERVICE_GET(dev, HDF_IFACE_FLASH,
                                             HDF_ABI_FLASH, HDF_ABI_FLASH, flash_ops_t);
    if (ops == NULL) { (void)hdf_device_put(dev); return NULL; }
    return ops;                  /* 注意：dev 引用由各用例自行 put */
}

/* ═════════════ T1 分区窗口与介质几何 ═════════════ */

static void test_geometry(void)
{
    t_begin("T1 分区窗口（size / erase_size）");

    CHECK(prepare() == HDF_OK, "prepare/hdf_init 失败");

    hdf_device_t dev = hdf_device_get_role("storage.main");
    CHECK(dev != NULL, "storage.main 未找到");
    const flash_ops_t *f = HDF_SERVICE_GET(dev, HDF_IFACE_FLASH,
                                           HDF_ABI_FLASH, HDF_ABI_FLASH, flash_ops_t);
    CHECK(f != NULL, "取 flash ops 失败");

    CHECK(f->size(dev) == 57344u, "分区大小应为 57344，实为 %u", (unsigned)f->size(dev));
    CHECK(f->erase_size(dev) == 256u, "扇区大小应为 256，实为 %u", (unsigned)f->erase_size(dev));

    /* 新片：读到全 0xFF */
    uint8_t b[4];
    CHECK(f->read(dev, 0, b, sizeof(b)) == HDF_OK, "新片读失败");
    for (int i = 0; i < 4; i++)
        CHECK(b[i] == 0xFF, "新片第 %d 字节应为 0xFF，实为 0x%02X", i, (unsigned)b[i]);

    CHECK(hdf_device_put(dev) == HDF_OK, "put 失败");
    t_pass();
}

/* ═════════════ T2 NOR 写约束（只能 1→0）═════════════ */

static void test_nor_write(void)
{
    t_begin("T2 NOR 写约束（只能 1→0）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    hdf_device_t dev = hdf_device_get_role("storage.main");
    CHECK(dev != NULL, "未找到设备");
    const flash_ops_t *f = HDF_SERVICE_GET(dev, HDF_IFACE_FLASH,
                                           HDF_ABI_FLASH, HDF_ABI_FLASH, flash_ops_t);
    CHECK(f != NULL, "取 flash ops 失败");

    /* 首次写：0xFF → 0xAB（1→0 合法） */
    const uint8_t v1[2] = { 0xAB, 0x55 };
    CHECK(f->write(dev, 0, v1, sizeof(v1)) == HDF_OK, "首次写失败");
    CHECK(hdf_host_flash_peek(0) == 0xAB && hdf_host_flash_peek(1) == 0x55,
          "写后回读与预期不符");

    /* 再写：0xAB → 0x03（只把 1 写成 0，合法） */
    const uint8_t v2 = 0x03;
    CHECK(f->write(dev, 0, &v2, 1) == HDF_OK, "合法 1→0 写失败");
    CHECK(hdf_host_flash_peek(0) == 0x03, "写后应变为 0x03");

    /* 非法：把 0 写成 1（0x03 → 0xFF）必须报 HDF_E_STATE */
    const uint8_t v3 = 0xFF;
    CHECK(f->write(dev, 0, &v3, 1) == HDF_E_STATE, "未擦除就写 1 竟然成功");

    CHECK(hdf_device_put(dev) == HDF_OK, "put 失败");
    t_pass();
}

/* ═════════════ T3 扇区擦除与对齐 ═════════════ */

static void test_erase(void)
{
    t_begin("T3 扇区擦除与对齐");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    hdf_device_t dev = hdf_device_get_role("storage.main");
    CHECK(dev != NULL, "未找到设备");
    const flash_ops_t *f = HDF_SERVICE_GET(dev, HDF_IFACE_FLASH,
                                           HDF_ABI_FLASH, HDF_ABI_FLASH, flash_ops_t);
    CHECK(f != NULL, "取 flash ops 失败");

    /* 写脏一个扇区再擦回 0xFF */
    const uint8_t v = 0x00;
    CHECK(f->write(dev, 0, &v, 1) == HDF_OK, "写脏失败");
    CHECK(hdf_host_flash_peek(0) == 0x00, "写脏后应为 0x00");

    CHECK(f->erase(dev, 0, 256) == HDF_OK, "整扇区擦除失败");
    CHECK(hdf_host_flash_peek(0) == 0xFF, "擦除后应为 0xFF");

    /* 非对齐擦除必须被拦 */
    CHECK(f->erase(dev, 1, 256) == HDF_E_INVAL, "非对齐擦除竟然成功");
    CHECK(f->erase(dev, 0, 100) == HDF_E_INVAL, "非扇区整数倍擦除竟然成功");

    /* 越界读/写必须被拦 */
    uint8_t b;
    CHECK(f->read(dev, 57344u, &b, 1) == HDF_E_INVAL, "越界读竟然成功");
    CHECK(f->write(dev, 57344u, &b, 1) == HDF_E_INVAL, "越界写竟然成功");

    CHECK(hdf_device_put(dev) == HDF_OK, "put 失败");
    t_pass();
}

/* ═════════════ T4 故障注入（fail_next / torn，adapter 层）═════════════ */

static void test_fault_inject(void)
{
    t_begin("T4 故障注入（fail_next / torn）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    hdf_device_t dev = hdf_device_get_role("storage.main");
    CHECK(dev != NULL, "未找到设备");
    const flash_ops_t *f = HDF_SERVICE_GET(dev, HDF_IFACE_FLASH,
                                           HDF_ABI_FLASH, HDF_ABI_FLASH, flash_ops_t);
    CHECK(f != NULL, "取 flash ops 失败");

    /* fail_next：整次写失败，介质不变 */
    const uint8_t w[4] = { 0x11, 0x22, 0x33, 0x44 };
    hdf_flash_fail_next(1);
    CHECK(f->write(dev, 0, w, sizeof(w)) == HDF_E_IO, "注入整次失败后写竟然成功");
    CHECK(hdf_host_flash_peek(0) == 0xFF, "整次失败后介质不应被改动");

    /* 注入已消费：下一次写应成功 */
    CHECK(f->write(dev, 0, w, sizeof(w)) == HDF_OK, "注入消费后写失败");
    CHECK(hdf_host_flash_peek(0) == 0x11, "写后首字节应为 0x11");

    /* 擦除同样可注入失败 */
    hdf_flash_fail_next(1);
    CHECK(f->erase(dev, 0, 256) == HDF_E_IO, "注入擦除失败后擦竟然成功");
    CHECK(hdf_host_flash_peek(0) == 0x11, "擦除失败后介质不应被改动");

    /* torn：第 1 次写只落前 2 字节后返回失败（半写） */
    hdf_flash_fault_reset();
    hdf_host_flash_reset();
    hdf_flash_set_torn(1, 2);
    CHECK(f->write(dev, 0, w, sizeof(w)) == HDF_E_IO, "截断写应返回失败");
    CHECK(hdf_host_flash_peek(0) == 0x11 && hdf_host_flash_peek(1) == 0x22,
          "截断写应已落前 2 字节");
    CHECK(hdf_host_flash_peek(2) == 0xFF && hdf_host_flash_peek(3) == 0xFF,
          "截断写后第 3/4 字节不应被改动");

    CHECK(hdf_device_put(dev) == HDF_OK, "put 失败");
    t_pass();
}

/* ═════════════ T5 LL 绑定校验（set_ll / ll_get）═════════════ */

static void test_ll_binding(void)
{
    t_begin("T5 LL 绑定校验（set_ll / ll_get）");

    hdf_registry_reset();

    /* 非法 LL 必须被拒：缺 read / write / erase / size / erase_size 任一都算坏契约 */
    const flash_ll_ops_t bad = { 0 };
    CHECK(hdf_flash_set_ll(NULL, NULL) == HDF_E_INVAL, "set_ll(NULL) 应返回 INVAL");
    CHECK(hdf_flash_set_ll(&bad, NULL) == HDF_E_INVAL, "缺全函数的 LL 应被拒");

    /* 合法绑定后 ll_get 应能取回同一份 */
    CHECK(hdf_bring_host_flash() == HDF_OK, "绑定 host flash LL 失败");
    void *hw = NULL;
    const flash_ll_ops_t *got = hdf_flash_ll_get(&hw);
    CHECK(got != NULL && got->read != NULL && got->write != NULL, "ll_get 取不到完整 LL");

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== Flash HDI 链路验证（V0.6 / D-V6-06）===\n");

    test_geometry();
    test_nor_write();
    test_erase();
    test_fault_inject();
    test_ll_binding();

    hdf_deinit();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
