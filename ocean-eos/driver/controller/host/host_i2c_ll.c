/*
 * host_i2c_ll.c —— I2C 控制器的 host（PC）实现
 *
 * 不模拟电气行为，只模拟"总线上有没有器件应答"：
 *   - 没注册 fake 器件 → 一律 NACK（HDF_E_IO）
 *   - 注册了 → 由测试提供应答脚本
 *   - 可注入连续失败，用来验证 i2c_core 的重试次数与错误映射
 */

#include <stddef.h>

#include "hdf_internal.h"

static host_i2c_fake_fn g_fake;
static int              g_fail_next;
static uint32_t         g_count;

static int host_i2c_init(void *hw, uint32_t speed_hz)
{
    (void)hw; (void)speed_hz;
    /* 注意：这里**不能** reset 假器件表。
       init 是"硬件初始化"，而 fake 是测试注入的状态；在这里清掉会让
       "先 set_fake、后 hdf_init" 的用例全部变成"总线无器件"。
       要清状态由测试自己调 hdf_host_i2c_reset()。 */
    return HDF_OK;
}

static int host_i2c_transfer(void *hw, uint16_t addr7, const uint8_t *tx, size_t txlen,
                             uint8_t *rx, size_t rxlen, uint32_t timeout_us)
{
    (void)hw; (void)timeout_us;
    g_count++;

    if (g_fail_next > 0) {          /* 注入总线错误（NACK / 仲裁丢失） */
        g_fail_next--;
        return HDF_E_IO;
    }
    /* 旧式单回调优先（V0.1 用例仍用它）；否则走统一 mock 层。
       V0.2 起新用例一律用 hdf_mock_attach，好处是事务记录与失败注入共用一套。 */
    if (g_fake != NULL) return g_fake(addr7, tx, txlen, rx, rxlen);

    int rc = hdf_mock_dispatch(HDF_MOCK_I2C, addr7, tx, txlen, rx, rxlen);
    return (rc == HDF_E_NODEV) ? HDF_E_IO : rc;   /* 总线上没器件 → NACK */
}

const i2c_ll_ops_t hdf_host_i2c_ops = {
    .init     = host_i2c_init,
    .transfer = host_i2c_transfer,
};

void hdf_host_i2c_reset(void)
{
    g_fake = NULL;
    g_fail_next = 0;
    g_count = 0;
}

void hdf_host_i2c_set_fake(host_i2c_fake_fn fn)
{
    g_fake = fn;
}

void hdf_host_i2c_fail_next(int n)
{
    g_fail_next = n;
}

uint32_t hdf_host_i2c_transfers(void)
{
    return g_count;
}
