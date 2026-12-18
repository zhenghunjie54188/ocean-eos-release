/*
 * flash_core.c —— Flash 平台核心（OS 无关、MCU 无关）
 *
 * V0.6（D-V6-06）：flash 归位四层。此前 host_flash.c 直接实现 flash_ops_t
 * 挂到 HDI，既没有 flash_core.c，也没有 flash_ll_ops_t —— 7 类外设里只有
 * flash 走两层。本文件补上缺失的"事务语义层"，与 gpio/i2c/uart 等对齐：
 *
 *   flash_core.c（本文件）              —— 分区窗口、越界/对齐校验、错误映射、故障注入
 *   controller/<soc>/<soc>_flash_ll.c   —— 只碰寄存器/存储介质，实现 flash_ll_ops_t
 *
 * 本文件不得出现任何 OS 头；也不得直接操作存储介质。
 */

#include <string.h>

#include "hdf_internal.h"

/* LL 实现由 controller/<soc>/ 绑定（host 侧由 hdf_mcu_init → hdf_bring_host_flash），
 * 整个系统只有一份。 */
static const flash_ll_ops_t *g_ll;
static void                 *g_hw;

int hdf_flash_set_ll(const flash_ll_ops_t *ll, void *hw)
{
    if (ll == NULL || ll->read == NULL || ll->write == NULL ||
        ll->erase == NULL || ll->size == NULL || ll->erase_size == NULL)
        return HDF_E_INVAL;
    g_ll = ll;
    g_hw = hw;
    (void)hdf_ll_bind(HDF_IFACE_FLASH, (const void *)ll, hw);
    return HDF_OK;
}

const flash_ll_ops_t *hdf_flash_ll_get(void **hw_out)
{
    if (hw_out != NULL) *hw_out = g_hw;
    return g_ll;
}

/* ─────────── 分区设备（每个 /dev/flashN 一个窗口：base + size）─────────── */

#define FLASH_MAX_DEV 2u

typedef struct {
    uint32_t base;   /* 在本控制器可寻址空间内的起始偏移；当前恒 0 */
    uint32_t size;   /* 本分区窗口大小；init 时由 LL->size() 填 */
    uint8_t  used;
} flash_priv_t;

static flash_priv_t g_devs[FLASH_MAX_DEV];

static flash_priv_t *dev_alloc(void)
{
    for (uint32_t i = 0; i < FLASH_MAX_DEV; i++) {
        if (!g_devs[i].used) { g_devs[i].used = 1; return &g_devs[i]; }
    }
    return NULL;
}

static void dev_free(flash_priv_t *p)
{
    if (p != NULL) p->used = 0;
}

/* ─────────── 故障注入（D-V6-09：钩子放 adapter，任何 LL 自动获得）───────────
 *
 * 照抄 V0.5 host_flash.c 的 g_fail_next / g_torn_nth 模式（已被 fs 测试验证）：
 *   fail_next —— 整次写/擦失败，模拟掉电/坏块
 *   torn      —— 第 nth 次写只落 cut_at 字节后返回失败，模拟扇区内写到一半断电
 * 两者覆盖的失败形态不同，掉电一致性用例要都跑一遍。
 */

static int      g_fail_next;
static uint32_t g_writes;
static uint32_t g_torn_nth;
static size_t   g_torn_cut;

void hdf_flash_fail_next(int n) { g_fail_next = n; }

void hdf_flash_set_torn(uint32_t nth, size_t cut_at)
{
    g_writes   = 0;
    g_torn_nth = nth;
    g_torn_cut = cut_at;
}

void hdf_flash_fault_reset(void)
{
    g_fail_next = 0;
    g_writes    = 0;
    g_torn_nth  = 0;
    g_torn_cut  = 0;
}

/* ─────────── 对外 ops ─────────── */

static int flash_op_read(hdf_device_t dev, uint32_t off, void *buf, size_t len)
{
    flash_priv_t *p = (dev != NULL) ? (flash_priv_t *)dev->priv : NULL;
    if (p == NULL || buf == NULL) return HDF_E_INVAL;
    if (off > p->size || len > p->size - off) return HDF_E_INVAL;
    return g_ll->read(g_hw, p->base + off, buf, len);
}

static int flash_op_write(hdf_device_t dev, uint32_t off, const void *buf, size_t len)
{
    flash_priv_t *p = (dev != NULL) ? (flash_priv_t *)dev->priv : NULL;
    if (p == NULL || buf == NULL) return HDF_E_INVAL;
    if (off > p->size || len > p->size - off) return HDF_E_INVAL;

    if (g_fail_next > 0) { g_fail_next--; return HDF_E_IO; }

    const uint8_t *src = (const uint8_t *)buf;

    g_writes++;
    if (g_torn_nth != 0u && g_writes == g_torn_nth) {
        g_torn_nth = 0u;                                   /* 一次性 */
        size_t n = (g_torn_cut < len) ? g_torn_cut : len;
        if (n > 0u) (void)g_ll->write(g_hw, p->base + off, src, n);
        return HDF_E_IO;                                   /* 半写仍报失败 */
    }

    return g_ll->write(g_hw, p->base + off, src, len);
}

static int flash_op_erase(hdf_device_t dev, uint32_t off, size_t len)
{
    flash_priv_t *p = (dev != NULL) ? (flash_priv_t *)dev->priv : NULL;
    if (p == NULL) return HDF_E_INVAL;

    uint32_t es = g_ll->erase_size(g_hw);
    if (es == 0u) return HDF_E_STATE;                      /* LL 未正确声明扇区 */
    if ((off % es) != 0u || (len % es) != 0u) return HDF_E_INVAL;   /* 必须扇区对齐 */
    if (off > p->size || len > p->size - off) return HDF_E_INVAL;

    if (g_fail_next > 0) { g_fail_next--; return HDF_E_IO; }

    return g_ll->erase(g_hw, p->base + off, len);
}

static uint32_t flash_op_size(hdf_device_t dev)
{
    flash_priv_t *p = (dev != NULL) ? (flash_priv_t *)dev->priv : NULL;
    return (p != NULL) ? p->size : 0u;
}

static uint32_t flash_op_erase_size(hdf_device_t dev)
{
    (void)dev;
    return g_ll->erase_size(g_hw);
}

static const flash_ops_t g_flash_ops = {
    .read       = flash_op_read,
    .write      = flash_op_write,
    .erase      = flash_op_erase,
    .size       = flash_op_size,
    .erase_size = flash_op_erase_size,
};

/* ─────────── 驱动入口 ─────────── */

static int flash_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;
    if (g_ll == NULL) {
        HDF_LOG_E("flash bind: 未绑定 LL 实现（hdf_flash_set_ll 未调用）");
        return HDF_E_NODEV;
    }

    flash_priv_t *p = dev_alloc();
    if (p == NULL) return HDF_E_NOMEM;
    p->base = 0u;                 /* 当前单分区：base 恒 0；多分区时由板级 cfg 提供 */
    p->size = 0u;

    dev->priv         = p;
    dev->service_ops  = NULL;     /* init 后再挂，避免未初始化就被取到 */
    dev->service_type = HDF_IFACE_FLASH;
    dev->service_abi  = HDF_ABI_FLASH;
    return HDF_OK;
}

static int flash_init(hdf_device_t dev)
{
    flash_priv_t *p = (dev != NULL) ? (flash_priv_t *)dev->priv : NULL;
    if (p == NULL) return HDF_E_STATE;
    if (g_ll == NULL) return HDF_E_STATE;

    p->size         = g_ll->size(g_hw);
    dev->caps       = g_ll->caps;      /* B3：能力位由 LL 声明，core 只转达 */
    dev->service_ops = &g_flash_ops;   /* 就绪后才对外暴露 */
    return HDF_OK;
}

static void flash_release(hdf_device_t dev)
{
    if (dev == NULL) return;
    dev_free((flash_priv_t *)dev->priv);
    dev->priv = NULL;
}

const hdf_driver_entry_t hdf_driver_flash = {
    .name    = "flash",
    .bind    = flash_bind,
    .init    = flash_init,
    .release = flash_release,
};
