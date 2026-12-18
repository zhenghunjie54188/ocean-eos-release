/*
 * version.c —— 版本号单一来源（kernel/utils）
 *
 * 规矩（V0.5 §4.1 utils）：
 *   版本号只在本文件定义一次。其它地方要报版本，调 osal_version() / eos_version_str()，
 *   不许各自 #define —— 两处版本号必然有一处忘记改，而版本号写错的后果是
 *   现场日志与发布记录对不上，比崩溃难查。
 *
 * 编码：major<<16 | minor<<8 | patch（与 git tag 手工对齐）
 */

#include <stdio.h>

#include "kal.h"

#define EOS_VERSION_MAJOR 0u
#define EOS_VERSION_MINOR 5u
#define EOS_VERSION_PATCH 0u

#define EOS_VERSION_PACKED                                              \
    ((EOS_VERSION_MAJOR << 16) | (EOS_VERSION_MINOR << 8) | EOS_VERSION_PATCH)

uint32_t osal_version(void)
{
    return EOS_VERSION_PACKED;
}

/* "0.5.0" —— 静态缓冲由调用方提供，不返回指向静态区的指针（多线程下会被覆盖） */
const char *eos_version_str(char *buf, unsigned cap)
{
    if (buf == NULL || cap == 0u) return "";
    (void)snprintf(buf, cap, "%u.%u.%u",
                   (unsigned)EOS_VERSION_MAJOR, (unsigned)EOS_VERSION_MINOR,
                   (unsigned)EOS_VERSION_PATCH);
    return buf;
}
