/*
 * host_gpio_ll.c —— GPIO 控制器的 host（PC）实现
 *
 * 用途：在 PC 上跑通"设备树 → 驱动 → ops"整条链路，不需要板子。
 * 它把引脚状态记在内存里，读回的就是写进去的（没有真实电气行为）。
 *
 * 严禁用于产品：真实板子用 platform/mcu/stm32f4_gpio_ll.c。
 */

#include <string.h>

#include "hdf_internal.h"

/* 引脚索引：(port * 32 + num)，最多 8 个端口 × 32 脚 */
#define HOST_PIN_SLOTS 256

static uint8_t g_dir[HOST_PIN_SLOTS];
static uint8_t g_level[HOST_PIN_SLOTS];
static uint8_t g_pull[HOST_PIN_SLOTS];

static int idx_of(uint16_t pin)
{
    int port = (int)HDF_PIN_PORT(pin);
    int num  = (int)HDF_PIN_NUM(pin);
    if (num >= 32) return -1;
    int i = port * 32 + num;
    return (i >= 0 && i < HOST_PIN_SLOTS) ? i : -1;
}

static int host_set_dir(void *hw, uint16_t pin, uint8_t out)
{
    (void)hw;
    int i = idx_of(pin);
    if (i < 0) return HDF_E_INVAL;
    g_dir[i] = (out != 0) ? 1 : 0;
    return HDF_OK;
}

static int host_write(void *hw, uint16_t pin, uint8_t level)
{
    (void)hw;
    int i = idx_of(pin);
    if (i < 0) return HDF_E_INVAL;
    /* 输入引脚写电平属调用方错误：明确报错，不静默忽略 */
    if (!g_dir[i]) return HDF_E_STATE;
    g_level[i] = (level != 0) ? 1 : 0;
    return HDF_OK;
}

static int host_read(void *hw, uint16_t pin, uint8_t *level)
{
    (void)hw;
    if (level == NULL) return HDF_E_INVAL;
    int i = idx_of(pin);
    if (i < 0) return HDF_E_INVAL;
    *level = g_level[i];
    return HDF_OK;
}

static int host_set_pull(void *hw, uint16_t pin, uint8_t pull)
{
    (void)hw;
    int i = idx_of(pin);
    if (i < 0) return HDF_E_INVAL;
    g_pull[i] = pull;
    return HDF_OK;
}

static const gpio_ll_ops_t g_host_ll = {
    .set_dir  = host_set_dir,
    .write    = host_write,
    .read     = host_read,
    .set_pull = host_set_pull,
};

int hdf_host_gpio_init(void)
{
    hdf_host_gpio_reset();
    return hdf_gpio_set_ll(&g_host_ll, NULL);
}

/* MCU 初始化钩子（hdf_init 调用）：把本平台的 LL 实现绑上去。
   GPIO 与 I2C 都绑——它们是同一个 MCU 的不同控制器，放一起才符合"换 MCU 只改这里"。 */
extern const i2c_ll_ops_t hdf_host_i2c_ops;

int hdf_mcu_init(void)
{
    int rc = hdf_host_gpio_init();
    if (rc != HDF_OK) return rc;
    rc = hdf_i2c_set_ll(&hdf_host_i2c_ops, NULL);
    if (rc != HDF_OK) return rc;

    /* V0.2：6 类外设一次绑完。各 bring 只绑 LL、不 reset 状态，
       否则"先注入再 hdf_init"的用例会被悄悄清空（与 host_i2c 同一教训）。 */
    rc = hdf_bring_host_uart();
    if (rc != HDF_OK) return rc;
    rc = hdf_bring_host_spi();
    if (rc != HDF_OK) return rc;
    rc = hdf_bring_host_pwm();
    if (rc != HDF_OK) return rc;
    rc = hdf_bring_host_adc();
    if (rc != HDF_OK) return rc;
    /* V0.6（D-V6-06）：flash 归位四层后，host 侧也要绑 flash LL。 */
    return hdf_bring_host_flash();
}

void hdf_host_gpio_reset(void)
{
    memset(g_dir, 0, sizeof(g_dir));
    memset(g_level, 0, sizeof(g_level));
    memset(g_pull, 0, sizeof(g_pull));
}

uint8_t hdf_host_gpio_peek(uint16_t pin)
{
    int i = idx_of(pin);
    return (i >= 0) ? g_level[i] : 0;
}
