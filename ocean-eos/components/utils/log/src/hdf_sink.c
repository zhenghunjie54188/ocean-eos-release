/*
 * hdf_sink.c —— HDF 日志 → log 组件的后端适配（V0.4 W0）
 *
 * 为什么需要这一层（V0.3 留下的空壳）：
 *   hdf_log_set_backend() 在 V0.2 就存在，但 registry.c 里只把指针存下来，注释写
 *   "S3 接入 log 组件时改为格式化到栈缓冲"。结果是 ARM 上 HDF 的启动日志一直走
 *   fprintf(stderr)：裸机没有 stderr，probe 失败在板上等于"静默不启动"。
 *
 * 方向为什么是从组件往 HDF 注入，而不是 HDF 直接调 log：
 *   H1 规定本层不得依赖上层。由 log 组件主动接管，HDF 侧只认一个函数指针，
 *   依赖方向天然正确（components → driver 是允许的，反过来不行）。
 *
 * 契约见 hdf.h 的 hdf_log_set_backend 注释：HDF 交过来的是**已格式化正文**，
 * 这里只需转成 log 组件的级别再入队，不要再碰格式串。
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

#include "hdf_types.h"       /* hdf_log_set_backend 本来就在 HDI，之前白引了框架头 */
#include "log.h"

#define HDF_LOG_BUF 128u        /* 与 driver/framework/utils/log.c 的栈缓冲同量级 */

static void hdf_log_to_component(uint8_t level, const char *tag, const char *fmt, ...)
{
    char    buf[HDF_LOG_BUF];
    va_list ap;

    if (fmt == NULL) return;

    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;

    /* HDF 级别：1=E 2=W 3=I（见 hdf.h 的 HDF_LOG_E/W/I） */
    log_level_t lvl = (level == 1) ? LOG_LVL_ERROR
                    : (level == 2) ? LOG_LVL_WARN
                                   : LOG_LVL_INFO;

    /* 必须走 "%s"：正文里带寄存器值（如 "0x%08X" 已展开）时若当格式串用，
       一个 % 就能让这条日志变成未定义行为——这正是 HDF 报错最常出现的场景。 */
    (void)log_write(lvl, tag, "%s", buf);
}

void log_attach_hdf(void)
{
    hdf_log_set_backend(hdf_log_to_component);
}
