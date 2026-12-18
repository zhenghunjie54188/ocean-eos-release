/*
 * dump.c —— hexdump / 寄存器打印（kernel/utils）
 *
 * 为什么放在 utils 而不是 ext/diag：这是纯格式化，不含策略（不判故障、不存现场）。
 * ext/diag 负责"什么时候 dump"，这里只负责"怎么 dump"。
 *
 * 约束：单行 <= 96 B，不用动态内存；栈占用约 128 B —— 允许在故障路径里调用。
 */

#include <stdio.h>

#include "utils.h"

void eos_hexdump(const char *tag, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    const char *t = (tag != NULL) ? tag : "dump";

    if (p == NULL) {
        (void)printf("[%s] (null) len=%u\n", t, (unsigned)len);
        return;
    }

    for (size_t off = 0; off < len; off += 16u) {
        char line[80];
        int n = 0;
        n += snprintf(line + n, sizeof(line) - (size_t)n, "[%s] %04x:", t, (unsigned)off);
        for (size_t i = 0; i < 16u && off + i < len; i++) {
            n += snprintf(line + n, sizeof(line) - (size_t)n, " %02x", p[off + i]);
        }
        (void)puts(line);
    }
}
