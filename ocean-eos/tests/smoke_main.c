/*
 * smoke_main.c —— S0a 冒烟入口
 *
 * 目的：证明 CMake 链路（configure → 编译 → 链接 → 运行 → ctest）是通的。
 * S0b 落地 osal_conformance/test_osal.c 后，本文件自动让位（见 tests/CMakeLists.txt）。
 *
 * 只使用 OSAL 公共接口，不依赖任何 port 实现，因此在 port 尚未实现的阶段也能链接。
 */

#include <stdio.h>
#include <stdint.h>

#include "kal.h"

int main(void)
{
    const uint32_t ver = osal_version();

    printf("OCEAN_eOS skeleton OK\n");
    printf("  osal version : %u.%u.%u\n",
           (unsigned)((ver >> 16) & 0xFFu),
           (unsigned)((ver >> 8) & 0xFFu),
           (unsigned)(ver & 0xFFu));
    printf("  OSAL_PRIO_MAX: %u\n", (unsigned)OSAL_PRIO_MAX);
    printf("  OSAL_OK      : %d (%s)\n", OSAL_OK, osal_err_str(OSAL_OK));
    printf("  OSAL_E_TIMEOUT: %d (%s)\n", OSAL_E_TIMEOUT, osal_err_str(OSAL_E_TIMEOUT));
    printf("  size         : uint64_t=%u bytes\n", (unsigned)sizeof(uint64_t));

    /* 编译期自检：错误码分段必须都为负、OK 为 0 */
    if (OSAL_OK != 0 || OSAL_E_TIMEOUT >= 0) {
        fprintf(stderr, "FAIL: error code convention broken\n");
        return 1;
    }

    return 0;
}
