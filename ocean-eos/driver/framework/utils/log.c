/*
 * log.c —— 驱动层日志出口（framework/utils）
 *
 * 从 registry.c 拆出：日志不属于注册表，只是因为"注册表先写、日志就近放"
 * 才在那里待了三个版本。放 utils 的理由是它无状态、无依赖、谁都能用。
 *
 * 契约见 hdf_types.h 的「日志」段（128 B 栈缓冲 + 已格式化正文 + 后端可换）。
 */

#include <stdarg.h>
#include <stdio.h>

#include "hdf_types.h"

static hdf_log_fn g_log_backend;

void hdf_log_set_backend(hdf_log_fn fn)
{
    g_log_backend = fn;
}

void hdf_log_emit(uint8_t level, const char *tag, const char *fmt, ...)
{
    /* 栈缓冲而不是静态缓冲：日志可能来自不同上下文（probe / 错误路径），
       静态缓冲在并发下会互相覆盖，而这类覆盖只会表现为"日志串了一行"，极难追。 */
    char    buf[128];
    va_list ap;

    /* 先格式化到栈缓冲：只有格式化完之后才能交给后端 —— 后端签名是可变参，
       va_list 无法转发，所以「转给后端」只能走「已格式化正文 + %s」。 */
    buf[0] = '\0';
    if (fmt != NULL) {
        va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (n < 0) buf[0] = '\0';
    }

    if (g_log_backend != NULL) {
        g_log_backend(level, (tag != NULL) ? tag : "driver", "%s", buf);
        return;
    }

    /* 未注入后端时的默认出口：写 stderr。接上 log 组件后走上面那条路，
       这里保底保证「没有日志组件也能看到启动失败原因」。 */
    fprintf(stderr, "[drv/%c] %s: ",
            (level == 1) ? 'E' : (level == 2) ? 'W' : 'I',
            (tag != NULL) ? tag : "driver");
    fputs(buf, stderr);
    fputc('\n', stderr);
}
