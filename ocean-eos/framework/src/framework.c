/*
 * framework.c —— 业务框架层聚合信息（版本 / 诊断）
 */

#include <stdio.h>

#include "framework.h"
#include "eos.h"            /* V0.9 / V9-29：聚合入口（eos_check_api 声明；含 eos_version.h） */
#include "fnd_app.h"
#include "fnd_ability.h"

const char *framework_version(void)
{
    return "framework/" "1";
}

/* V0.9 / V9-29：聚合入口 eos.h 的 API/ABI 版本自检（纯比较，无副作用）。
 * 放 framework 而不是 foundation：eos.h 属业务框架层聚合入口，foundation 不得反向 include。 */
int eos_check_api(uint32_t expect_api)
{
    if (expect_api != (uint32_t)EOS_API_VERSION) return FND_E_INVAL;
    return FND_OK;
}

uint32_t framework_dump(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0u) return 0u;
    int n = snprintf(buf, cap,
                     "version=%s apps=%u want_routes=%u want_q=%u svc_cache=%u abilities=%u\n",
                     framework_version(),
                     (unsigned)fnd_app_count(),
                     (unsigned)want_count(),
                     (unsigned)want_pending(),
                     (unsigned)svc_count(),
                     (unsigned)fnd_ability_count());
    if (n < 0 || (size_t)n >= cap) {
        buf[0] = '\0';
        return 0u;
    }
    return (uint32_t)n;
}
