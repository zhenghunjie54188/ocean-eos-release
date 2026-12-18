/*
 * test_gui.c —— 图形子系统（V0.8 / V8-12）
 *
 * 覆盖：mock display 上 init / clear / fill_rect / text / flush 调用与参数 ·
 *       越界坐标夹紧不越写 · 无设备 NODEV · bpp/尺寸参数校验 · dirty 跳过
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>

#include "fnd_err.h"
#include "fnd_devmgr.h"
#include "driver_framework.h"
#include "gui.h"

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

/* ── mock display 设备 ── */
static int g_init_calls, g_fill_calls, g_blit_calls, g_bl_calls;
static uint16_t g_fill_w, g_fill_h, g_fill_color;
static uint16_t g_blit_w, g_blit_h;
static uint8_t  g_blit_copy[GUI_FB_BYTES];
static uint32_t g_blit_bytes;

static int mock_init(hdf_device_t dev) { (void)dev; g_init_calls++; return HDF_OK; }

static int mock_fill(hdf_device_t dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     uint16_t color)
{
    (void)dev; (void)x; (void)y;
    g_fill_calls++;
    g_fill_w = w;
    g_fill_h = h;
    g_fill_color = color;
    return HDF_OK;
}

static int mock_blit(hdf_device_t dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const void *data)
{
    (void)dev; (void)x; (void)y;
    g_blit_calls++;
    g_blit_w = w;
    g_blit_h = h;
    if (data != NULL) {
        uint32_t n = (uint32_t)((w + 7u) / 8u) * (uint32_t)h;
        if (n > sizeof(g_blit_copy)) n = sizeof(g_blit_copy);
        memcpy(g_blit_copy, data, n);
        g_blit_bytes = n;
    }
    return HDF_OK;
}

static int mock_backlight(hdf_device_t dev, uint8_t level)
{
    (void)dev; (void)level;
    g_bl_calls++;
    return HDF_OK;
}

static const display_ops_t g_mock_ops = {
    mock_init, mock_fill, mock_blit, mock_backlight
};

static int mock_bind(hdf_device_t dev)
{
    dev->service_type = HDF_IFACE_DISPLAY;
    dev->service_abi  = HDF_ABI_DISPLAY;
    dev->service_ops  = &g_mock_ops;
    return HDF_OK;
}

static const hdf_driver_entry_t g_mock_driver = {
    .name = "mock_display", .bind = mock_bind, .init = NULL, .release = NULL,
};

static const hdf_device_desc_t g_mock_desc = {
    .path = "/dev/mock/display", .driver = "mock_display",
    .role = "display.primary", .init_level = HDF_INIT_DEVICE,
};

static int setup_device(int present)
{
    gui_deinit();
    fnd_devmgr_reset();
    hdf_registry_reset();
    g_init_calls = g_fill_calls = g_blit_calls = g_bl_calls = 0;
    g_blit_bytes = 0;
    memset(g_blit_copy, 0, sizeof(g_blit_copy));
    if (!present) return 0;
    if (hdf_driver_register(&g_mock_driver) != HDF_OK) return -1;
    if (hdf_device_register(&g_mock_desc) != HDF_OK) return -2;
    if (hdf_device_probe(&g_mock_desc) != HDF_OK) return -3;
    return 0;
}

static void test_no_device_and_params(void)
{
    t_begin("G1 无设备 NODEV / 参数校验");

    CHECK(setup_device(0) == 0, "setup 失败");
    CHECK(gui_init(64, 32, 1) == FND_E_NODEV, "无设备应返回 FND_E_NODEV");
    CHECK(gui_clear(0) == FND_E_STATE, "未初始化应 E_STATE");
    CHECK(gui_flush() == FND_E_STATE, "未初始化 flush 应 E_STATE");

    CHECK(setup_device(1) == 0, "setup 失败");
    CHECK(gui_init(0, 32, 1) == FND_E_INVAL, "w=0 应 INVAL");
    CHECK(gui_init(64, 0, 1) == FND_E_INVAL, "h=0 应 INVAL");
    CHECK(gui_init(GUI_MAX_W + 1, 32, 1) == FND_E_INVAL, "超最大宽应 INVAL");
    CHECK(gui_init(64, 32, 16) == FND_E_UNSUP, "仅支持单色 1bpp");

    t_pass();
}

static void test_draw_and_flush(void)
{
    t_begin("G2 mock display：init/clear/fill_rect/text/progress/flush");

    CHECK(setup_device(1) == 0, "setup 失败");
    CHECK(gui_init(64, 32, 1) == FND_OK, "init 失败");
    CHECK(g_init_calls == 1, "display init 应被调用一次");
    CHECK(g_bl_calls == 1, "backlight 应被打开");
    CHECK(gui_init(64, 32, 1) == FND_E_STATE, "重复 init 应 E_STATE");

    CHECK(gui_clear(1) == FND_OK, "clear 失败");
    CHECK(g_fill_calls == 1 && g_fill_w == 64 && g_fill_h == 32 && g_fill_color == 1,
          "clear 应调用 fill 全屏（calls=%d %ux%u c=%u）",
          g_fill_calls, (unsigned)g_fill_w, (unsigned)g_fill_h, (unsigned)g_fill_color);

    CHECK(gui_flush() == FND_OK, "flush 失败");
    CHECK(g_blit_calls == 1 && g_blit_w == 64 && g_blit_h == 32,
          "flush 应调用 blit 全帧");
    CHECK(g_blit_bytes == (uint32_t)((64 / 8) * 32), "blit 数据长度不对：%u",
          (unsigned)g_blit_bytes);
    /* clear(1) 后帧缓冲应为全 1 */
    CHECK(g_blit_copy[0] == 0xFF && g_blit_copy[255] == 0xFF, "清屏后帧缓冲应全 1");

    /* 无变化再 flush：dirty 已清，不重复 blit */
    CHECK(gui_flush() == FND_OK, "二次 flush 失败");
    CHECK(g_blit_calls == 1, "无脏区域不应重复 blit");

    CHECK(gui_fill_rect(0, 0, 8, 8, 0) == FND_OK, "fill_rect 失败");
    CHECK(gui_flush() == FND_OK, "flush 失败");
    CHECK(g_blit_calls == 2, "绘制后 flush 应 blit");

    CHECK(gui_draw_text(2, 2, "OK", 1) == FND_OK, "draw_text 失败");
    CHECK(gui_flush() == FND_OK, "flush 失败");
    CHECK(g_blit_calls == 3, "text 后 flush 应 blit");
    CHECK(gui_draw_text(2, 20, "Hello, eOS!", 1) == FND_OK, "小写混合文本失败");
    CHECK(gui_draw_text(2, 20, NULL, 1) == FND_E_INVAL, "str NULL 应 INVAL");

    CHECK(gui_progress(0, 0, 20, 8, 50) == FND_OK, "progress 失败");
    CHECK(gui_progress(0, 0, 20, 8, 200) == FND_OK, "pct 超界应夹紧");
    CHECK(gui_progress(0, 0, 1, 8, 50) == FND_E_INVAL, "w<2 应 INVAL");
    CHECK(gui_flush() == FND_OK, "flush 失败");
    CHECK(g_blit_calls == 4, "progress 后 flush 应 blit");

    t_pass();
}

static void test_clamp(void)
{
    t_begin("G3 越界坐标夹紧（不越写帧缓冲）");

    CHECK(setup_device(1) == 0, "setup 失败");
    CHECK(gui_init(64, 32, 1) == FND_OK, "init 失败");
    CHECK(gui_flush() == FND_OK, "初始 flush 失败");
    int base = g_blit_calls;

    /* 完全越界 / 部分越界 / 溢出坐标：都返回 OK 且不越写（ASan 兜底） */
    CHECK(gui_fill_rect(60, 30, 100, 100, 1) == FND_OK, "部分越界失败");
    CHECK(gui_fill_rect(100, 0, 10, 10, 1) == FND_OK, "完全越界失败");
    CHECK(gui_fill_rect(65530, 65530, 100, 100, 1) == FND_OK, "溢出坐标失败");
    CHECK(gui_fill_rect(0, 0, 0, 10, 1) == FND_OK, "w=0 应无操作");
    CHECK(gui_draw_text(60, 30, "CLIPPED TEXT 1234567890", 1) == FND_OK, "文本裁剪失败");
    CHECK(gui_draw_text(65530, 10, "X", 1) == FND_OK, "文本溢出坐标失败");
    CHECK(gui_progress(60, 30, 20, 8, 100) == FND_OK, "进度条越界失败");

    CHECK(gui_flush() == FND_OK, "flush 失败");
    CHECK(g_blit_calls == base + 1, "越界绘制后 flush 仍应 blit 一次");

    CHECK(gui_deinit() == FND_OK, "deinit 失败");
    CHECK(gui_clear(0) == FND_E_STATE, "deinit 后应 E_STATE");
    CHECK(gui_deinit() == FND_OK, "重复 deinit 应 OK");
    CHECK(gui_init(64, 32, 1) == FND_OK, "deinit 后可重新 init");

    t_pass();
}

int main(void)
{
    printf("=== gui 图形子系统（V0.8）===\n");

    test_no_device_and_params();
    test_draw_and_flush();
    test_clamp();

    gui_deinit();
    fnd_devmgr_reset();
    hdf_registry_reset();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
