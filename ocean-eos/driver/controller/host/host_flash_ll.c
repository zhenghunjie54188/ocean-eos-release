/*
 * host_flash_ll.c —— Flash 存储的 host（PC）LL 实现
 *
 * 用途：让 kv / fs / ota 在 PC 上可测。行为按真实 NOR Flash 的约束来：
 *   - 写只能把 1 写成 0
 *   - 擦除以扇区为单位，擦完是 0xFF
 *   - 越界/未擦除就写 → 返回错误，而不是"悄悄成功"
 *
 * 这三条必须严格，否则 kv 的 A/B 逻辑在 PC 上过、上板就坏。
 *
 * V0.6（D-V6-06）：本文件由 peripheral/storage/host_flash.c 迁来，并**降为 LL**——
 * 只实现 flash_ll_ops_t，不再直接实现 HDI 的 flash_ops_t（那层职责交给
 * adapter/platform/flash_core.c）。故障注入（fail_next / torn）也随之升到 adapter，
 * 任何 flash LL 自动获得；本文件只剩"介质本身"：NOR 数组 + 读写擦。
 *
 * 严禁用于产品：真实板子用 controller/stm32f4/<soc>_flash_ll.c。
 */

#include <string.h>

#include "driver_pal.h"        /* 只 include PAL 契约（check_deps §5） */

/*
 * V0.2 涨到 56 KB，按固定分区（写在各组件宏里，运行期不做分配）：
 *   [0, 8K)      kv 双页（page0/1）
 *   [8K, 16K)    fs 双页（page2/3）
 *   [16K, 32K)   ota 槽 A
 *   [32K, 48K)   ota 槽 B
 *   [48K, 52K)   ota 元数据（pending 槽 + 试运行计数）
 * 与 STM32 侧的真实 flash 分区表保持同一套偏移，上板时只换 LL。
 */
#define HOST_FLASH_SIZE   57344u
#define HOST_FLASH_SECTOR 256u

static uint8_t g_flash[HOST_FLASH_SIZE];

/* ─────────── 介质原语（NOR 语义）─────────── */

static int hf_read(void *hw, uint32_t off, void *buf, size_t len)
{
    (void)hw;
    if (buf == NULL || off > HOST_FLASH_SIZE || len > HOST_FLASH_SIZE - off)
        return HDF_E_INVAL;
    memcpy(buf, &g_flash[off], len);
    return HDF_OK;
}

/* 按 NOR 语义落字节：只允许 1→0，违例返回 HDF_E_STATE（可能是半写） */
static int flash_put(uint32_t off, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t old = g_flash[off + i];
        if ((uint8_t)(old & src[i]) != src[i]) return HDF_E_STATE;
        g_flash[off + i] = (uint8_t)(old & src[i]);
    }
    return HDF_OK;
}

static int hf_write(void *hw, uint32_t off, const void *buf, size_t len)
{
    (void)hw;
    if (buf == NULL || off > HOST_FLASH_SIZE || len > HOST_FLASH_SIZE - off)
        return HDF_E_INVAL;
    return flash_put(off, (const uint8_t *)buf, len);
}

static int hf_erase(void *hw, uint32_t off, size_t len)
{
    (void)hw;
    if ((off % HOST_FLASH_SECTOR) != 0u || (len % HOST_FLASH_SECTOR) != 0u)
        return HDF_E_INVAL;                    /* 擦除必须扇区对齐 */
    if (off > HOST_FLASH_SIZE || len > HOST_FLASH_SIZE - off) return HDF_E_INVAL;

    memset(&g_flash[off], 0xFF, len);
    return HDF_OK;
}

static uint32_t hf_size(void *hw)        { (void)hw; return HOST_FLASH_SIZE; }
static uint32_t hf_erase_size(void *hw)  { (void)hw; return HOST_FLASH_SECTOR; }

static const flash_ll_ops_t g_host_flash_ll = {
    .read       = hf_read,
    .write      = hf_write,
    .erase      = hf_erase,
    .size       = hf_size,
    .erase_size = hf_erase_size,
    .caps       = HDF_FLASH_CAP_ERASE,
};

/* ─────────── LL 绑定与测试钩子 ─────────── */

int hdf_bring_host_flash(void)
{
    return hdf_flash_set_ll(&g_host_flash_ll, NULL);
}

void hdf_host_flash_reset(void)
{
    memset(g_flash, 0xFF, sizeof(g_flash));
}

uint8_t hdf_host_flash_peek(uint32_t off)
{
    return (off < HOST_FLASH_SIZE) ? g_flash[off] : 0xFFu;
}
