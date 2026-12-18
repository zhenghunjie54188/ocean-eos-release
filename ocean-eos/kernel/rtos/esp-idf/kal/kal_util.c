/*
 * kal_util.c —— ESP-IDF 端口的跨能力域 helper（唯一的一份）
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"   /* 含 freertos/FreeRTOS.h → xPortInIsrContext() */

void port_name_copy(char *dst, const char *src)
{
    if (src == NULL) { dst[0] = '\0'; return; }
    strncpy(dst, src, PORT_NAME_LEN - 1);
    dst[PORT_NAME_LEN - 1] = '\0';
}

/* 微秒 → tick，向上取整：非零超时绝不能退化成"不等待" */
TickType_t us_to_ticks(uint64_t us)
{
    if (us == OSAL_WAIT_FOREVER) return portMAX_DELAY;
    if (us == 0) return 0;

    uint64_t ticks = (us * (uint64_t)configTICK_RATE_HZ + 999999ull) / 1000000ull;
    if (ticks == 0) ticks = 1;
    if (ticks > (uint64_t)portMAX_DELAY) ticks = portMAX_DELAY;
    return (TickType_t)ticks;
}

uint32_t ipsr_read(void)
{
    return xPortInIsrContext() ? 1u : 0u;
}
