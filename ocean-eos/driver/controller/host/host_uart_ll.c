/*
 * host_uart_ll.c —— UART 控制器的 host（PC）后端
 *
 * 定位：native / freertos_posix 目标下的**真实后端**（内存模型），
 * 不是测试夹具。上板时换 stm32f4_uart_ll.c，上层代码不动。
 *
 * 模拟范围：
 *   - 发送：写进环形缓冲，测试可断言"到底发出去了哪些字节"（用于协议帧校验）
 *   - 接收：从注入队列取；空队列返回超时，部分数据返回 OK + 实际长度（契约 U2）
 *   - 帧参数：记录但不校验，能力位声明支持 5/6/7/8 + 校验位 + 2 停止位
 * 不模拟：波特率误差、FIFO 溢出、噪声误码 —— 这些只能上板看波形。
 */

#include <string.h>

#include "hdf_internal.h"

#define HOST_UART_TX_CAP 2048u
#define HOST_UART_RX_CAP 1024u

static uint8_t  g_tx[HOST_UART_TX_CAP];
static size_t   g_tx_len;

static uint8_t  g_rx[HOST_UART_RX_CAP];
static size_t   g_rx_head;
static size_t   g_rx_len;

static uint32_t g_baud;
static uint8_t  g_databits;
static uint8_t  g_parity;
static uint8_t  g_stopbits;
static int      g_fail_left;

/* ─────────────────────────── LL ─────────────────────────── */

static int host_uart_init(void *hw, uint32_t baud, uint8_t databits,
                          uint8_t parity, uint8_t stopbits)
{
    (void)hw;
    if (baud == 0u) return HDF_E_INVAL;

    g_baud     = baud;
    g_databits = databits;
    g_parity   = parity;
    g_stopbits = stopbits;
    /* 不 reset 收发缓冲：init 是"配置硬件"，清状态是测试的事（与 host_i2c 一致） */
    return HDF_OK;
}

static int host_uart_write(void *hw, const void *buf, size_t len, uint32_t timeout_us)
{
    (void)hw; (void)timeout_us;
    if (buf == NULL && len > 0) return HDF_E_INVAL;

    if (g_fail_left > 0) { g_fail_left--; return HDF_E_IO; }
    if (len > HOST_UART_TX_CAP - g_tx_len) return HDF_E_NOMEM;   /* U1：不半发 */

    memcpy(g_tx + g_tx_len, buf, len);
    g_tx_len += len;
    return HDF_OK;
}

static int host_uart_read(void *hw, void *buf, size_t len, uint32_t timeout_us, size_t *got)
{
    (void)hw; (void)timeout_us;
    if (buf == NULL || got == NULL) return HDF_E_INVAL;

    if (g_rx_len == 0) { *got = 0; return HDF_E_TIMEOUT; }        /* U2 */

    size_t n = (len < g_rx_len) ? len : g_rx_len;
    memcpy(buf, g_rx + g_rx_head, n);
    g_rx_head = (g_rx_head + n) % HOST_UART_RX_CAP;
    g_rx_len -= n;
    *got = n;
    return HDF_OK;
}

static int host_uart_flush(void *hw)
{
    (void)hw;
    g_tx_len = 0;
    return HDF_OK;
}

static const uart_ll_ops_t g_host_uart_ll = {
    .init   = host_uart_init,
    .write  = host_uart_write,
    .read   = host_uart_read,
    .flush  = host_uart_flush,
    .caps   = HDF_UART_CAP_5BIT | HDF_UART_CAP_6BIT | HDF_UART_CAP_7BIT |
              HDF_UART_CAP_8BIT | HDF_UART_CAP_PARITY | HDF_UART_CAP_2STOP |
              HDF_UART_CAP_RX_IRQ,
};

/* ─────────────────────────── 测试/诊断接口 ─────────────────────────── */

void hdf_host_uart_reset(void)
{
    memset(g_tx, 0, sizeof(g_tx));
    memset(g_rx, 0, sizeof(g_rx));
    g_tx_len = 0;
    g_rx_head = 0;
    g_rx_len = 0;
    g_baud = 0;
    g_databits = 0;
    g_parity = 0;
    g_stopbits = 0;
    g_fail_left = 0;
}

int hdf_host_uart_inject_rx(const void *buf, size_t len)
{
    if (buf == NULL && len > 0) return HDF_E_INVAL;
    if (len > HOST_UART_RX_CAP - g_rx_len) return HDF_E_NOMEM;

    size_t tail = (g_rx_head + g_rx_len) % HOST_UART_RX_CAP;
    size_t first = HOST_UART_RX_CAP - tail;
    if (first > len) first = len;
    memcpy(g_rx + tail, buf, first);
    if (len > first) memcpy(g_rx, (const uint8_t *)buf + first, len - first);
    g_rx_len += len;
    return HDF_OK;
}

uint32_t hdf_host_uart_tx_len(void)
{
    return (uint32_t)g_tx_len;
}

size_t hdf_host_uart_tx_copy(void *buf, size_t cap)
{
    if (buf == NULL || cap == 0) return 0;
    size_t n = (cap < g_tx_len) ? cap : g_tx_len;
    memcpy(buf, g_tx, n);
    return n;
}

void hdf_host_uart_fail_next(int n)
{
    g_fail_left = n;
}

uint32_t hdf_host_uart_baud(void)
{
    return g_baud;
}

uint32_t hdf_host_uart_databits(void) { return g_databits; }
uint32_t hdf_host_uart_stopbits(void) { return g_stopbits; }

int hdf_bring_host_uart(void)
{
    return hdf_uart_set_ll(&g_host_uart_ll, NULL);
}
