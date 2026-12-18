/*
 * gui.c —— 图形子系统实现（enhanced 集）
 *
 * 单缓冲帧存（1 bpp，最大 128×64=1 KB）+ 脏区标记；经 display HDI 输出：
 *   gui_init   → ops->init + backlight
 *   gui_clear  → ops->fill 全屏
 *   gui_flush  → ops->blit 全帧
 * 越界坐标统一夹紧，绝不越写帧缓冲（V8-12）。
 */

#include <string.h>

#include "eos_subsys.h"
#include "gui.h"
#include "fnd_err.h"
#if EOS_SUB_HARDWARE
#include "fnd_devmgr.h"
#include "hdf_types.h"
#include "hdf_system_if.h"
#include "display_if.h"
#endif
#include "samgr.h"

#if EOS_SUB_HARDWARE
/* 与 devmgr.c 的 struct fnd_dev 布局一致（同 devio.c 约定） */
struct fnd_dev_layout {
    hdf_device_t h;
    uint8_t      used;
};
#define TO_HDF(d) (((const struct fnd_dev_layout *)(d))->h)
#endif

static uint8_t g_fb[GUI_FB_BYTES];
static uint16_t g_w, g_h, g_stride;
static uint8_t  g_inited;
static uint8_t  g_dirty;
#if EOS_SUB_HARDWARE
static fnd_dev_t       g_dev;
static const display_ops_t *g_ops;
#endif

/* 5×7 内置字体：ASCII 32..95（小写映射到大写），5 列 × 7 行，bit0 = 顶行 */
static const uint8_t g_font[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00},
    {0x00,0x07,0x00,0x07,0x00}, {0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00}, {0x00,0x41,0x22,0x1C,0x00},
    {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08},
    {0x00,0x60,0x60,0x00,0x00}, {0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E},
    {0x00,0x36,0x36,0x00,0x00}, {0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E}, {0x7E,0x11,0x11,0x11,0x7E},
    {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41},
    {0x7F,0x09,0x09,0x09,0x01}, {0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40}, {0x7F,0x02,0x0C,0x02,0x7F},
    {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E},
    {0x7F,0x09,0x19,0x29,0x46}, {0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63}, {0x07,0x08,0x70,0x08,0x07},
    {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00},
    {0x04,0x02,0x01,0x02,0x04}, {0x40,0x40,0x40,0x40,0x40},
};

static void put_pixel(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= g_w || y >= g_h) return;
    uint8_t *p = &g_fb[(uint32_t)y * g_stride + (x >> 3)];
    uint8_t mask = (uint8_t)(1u << (x & 7u));
    if (color != 0u) *p |= mask;
    else             *p &= (uint8_t)~mask;
}

static void mark_dirty(void) { g_dirty = 1; }

int gui_init(uint16_t w, uint16_t h, uint8_t bpp)
{
    if (w == 0u || h == 0u || w > GUI_MAX_W || h > GUI_MAX_H) return FND_E_INVAL;
    if (bpp != 1u) return FND_E_UNSUP;          /* 单色以外需显式开预算 */
    if (g_inited) return FND_E_STATE;

#if EOS_SUB_HARDWARE
    fnd_dev_t dev = fnd_devmgr_get_role("display.primary");
    if (dev == NULL) return FND_E_NODEV;
    const display_ops_t *ops = (const display_ops_t *)hdf_service_check(
        (hdf_device_t)((const struct fnd_dev_layout *)dev)->h,
        HDF_IFACE_DISPLAY, HDF_ABI_DISPLAY, HDF_ABI_DISPLAY);
    if (ops == NULL) {
        (void)fnd_devmgr_put(dev);
        return FND_E_NOOPS;
    }
    if (ops->init != NULL && ops->init((hdf_device_t)((const struct fnd_dev_layout *)dev)->h) != HDF_OK) {
        (void)fnd_devmgr_put(dev);
        return FND_E_STATE;
    }
    if (ops->backlight != NULL)
        (void)ops->backlight((hdf_device_t)((const struct fnd_dev_layout *)dev)->h, 1u);

    g_dev = dev;
    g_ops = ops;
    g_w = w;
    g_h = h;
    g_stride = (uint16_t)((w + 7u) / 8u);
    memset(g_fb, 0, sizeof(g_fb));
    g_dirty = 1;
    g_inited = 1;
    return FND_OK;
#else
    (void)w; (void)h; (void)bpp;
    return FND_E_NODEV;                         /* 裁掉 hardware：无设备可输出 */
#endif
}

int gui_deinit(void)
{
#if EOS_SUB_HARDWARE
    if (g_dev != NULL) {
        (void)fnd_devmgr_put(g_dev);
        g_dev = NULL;
    }
    g_ops = NULL;
#endif
    g_inited = 0;
    g_dirty  = 0;
    g_w = 0; g_h = 0; g_stride = 0;
    return FND_OK;
}

int gui_clear(uint16_t color)
{
    if (!g_inited) return FND_E_STATE;

    memset(g_fb, (color != 0u) ? 0xFF : 0x00, (size_t)g_stride * (size_t)g_h);
    mark_dirty();
#if EOS_SUB_HARDWARE
    if (g_ops != NULL && g_ops->fill != NULL) {
        if (g_ops->fill(TO_HDF(g_dev), 0u, 0u, g_w, g_h, color) != HDF_OK)
            return FND_E_STATE;
    }
#endif
    return FND_OK;
}

int gui_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (!g_inited) return FND_E_STATE;
    if (w == 0u || h == 0u) return FND_OK;
    if (x >= g_w || y >= g_h) return FND_OK;

    uint32_t x1 = (uint32_t)x + (uint32_t)w;
    uint32_t y1 = (uint32_t)y + (uint32_t)h;
    if (x1 > g_w) x1 = g_w;
    if (y1 > g_h) y1 = g_h;

    for (uint32_t yy = y; yy < y1; yy++)
        for (uint32_t xx = x; xx < x1; xx++)
            put_pixel((uint16_t)xx, (uint16_t)yy, color);
    mark_dirty();
    return FND_OK;
}

int gui_draw_text(uint16_t x, uint16_t y, const char *str, uint16_t color)
{
    if (!g_inited) return FND_E_STATE;
    if (str == NULL) return FND_E_INVAL;

    uint32_t cx = x;
    for (; *str != '\0'; str++) {
        if (cx >= g_w) break;
        unsigned ch = (unsigned char)*str;
        if (ch >= (unsigned)'a' && ch <= (unsigned)'z') ch -= 32u;
        if (ch < 32u || ch > 95u) ch = (unsigned)'?';
        const uint8_t *glyph = g_font[ch - 32u];
        for (uint32_t col = 0; col < 5u; col++) {
            uint8_t bits = glyph[col];
            for (uint32_t row = 0; row < 7u; row++) {
                if ((bits & (1u << row)) != 0u)
                    put_pixel((uint16_t)(cx + col), (uint16_t)(y + row), color);
            }
        }
        cx += 6u;
    }
    mark_dirty();
    return FND_OK;
}

int gui_progress(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t pct)
{
    if (!g_inited) return FND_E_STATE;
    if (w < 2u || h < 2u) return FND_E_INVAL;
    if (pct > 100u) pct = 100u;

    (void)gui_fill_rect(x, y, w, h, 0u);           /* 背景 */
    uint32_t inner_w = (uint32_t)(w - 2u);
    uint32_t fill_w  = inner_w * (uint32_t)pct / 100u;
    if (fill_w > 0u)
        (void)gui_fill_rect((uint16_t)(x + 1u), (uint16_t)(y + 1u),
                            (uint16_t)fill_w, (uint16_t)(h - 2u), 1u);
    return FND_OK;
}

int gui_flush(void)
{
    if (!g_inited) return FND_E_STATE;
    if (!g_dirty) return FND_OK;
#if EOS_SUB_HARDWARE
    if (g_ops == NULL || g_ops->blit == NULL) return FND_E_NOOPS;
    if (g_ops->blit(TO_HDF(g_dev), 0u, 0u, g_w, g_h, g_fb) != HDF_OK)
        return FND_E_STATE;
#endif
    g_dirty = 0;
    return FND_OK;
}

typedef struct {
    int (*init)(uint16_t, uint16_t, uint8_t);
    int (*clear)(uint16_t);
    int (*fill_rect)(uint16_t, uint16_t, uint16_t, uint16_t, uint16_t);
    int (*draw_text)(uint16_t, uint16_t, const char *, uint16_t);
    int (*progress)(uint16_t, uint16_t, uint16_t, uint16_t, uint8_t);
    int (*flush)(void);
} gui_ops_t;

static const gui_ops_t g_gui_ops = {
    gui_init, gui_clear, gui_fill_rect, gui_draw_text, gui_progress, gui_flush
};

int gui_register_svc(void)
{
    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id         = SA_ID_GUI;
    d.name       = "gui";
    d.iface_type = "gui_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_READY;
    d.iface      = &g_gui_ops;
    return samgr_register_ready(&d);
}
