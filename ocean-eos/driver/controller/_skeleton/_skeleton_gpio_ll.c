/*
 * _skeleton_gpio_ll.c —— 新控制器 LL 模板（复制改名即可开工）
 *
 * 用法（见 docs/architecture/15-驱动开发指南.md §A）：
 *   1. 复制本文件为 controller/<soc>/<soc>_gpio_ll.c，<soc> 换成你的芯片名（如 stm32f4）
 *   2. 全局替换 `_skeleton` → 你的芯片名
 *   3. 把下面每个带 `TODO` 的桩函数替换成真实寄存器操作
 *   4. 在 controller/<soc>/bundle.json 里登记（已有则追加）
 *   5. 写一致性断言 tests/driver/test_gpio_ll.c，host 与目标 LL 各跑一遍
 *
 * 硬约束（driver_pal.h 契约，实现方必须遵守）：
 *   1. 允许忙等（同步寄存器操作），不得调用任何可能阻塞的 OS API
 *   2. 不得分配内存
 *   3. 出错返回 HDF_E_*，不要返回裸 errno
 *   4. 只 include "driver_pal.h"，不 include RTOS 头、不 include 框架内部头
 *
 * 每个函数开工前，先回答四个问题（答案写进函数头注释，不是只写在脑子里）：
 *   Q1 前置条件：时钟使能了吗？引脚复用配了吗？（谁负责——调用方还是本函数）
 *   Q2 超时行为：等标志位最多等多久？超时返回什么？（不要写"很大就安全"）
 *   Q3 回读自检：写使能位后回读确认了吗？读不回来走哪条路？
 *   Q4 ISR 安全性：这函数能在中断里调吗？不能的话由谁保证？
 */

#include <stddef.h>
#include <stdint.h>

#include "driver_pal.h"          /* 芯片侧只依赖 PAL 契约 */

/* ─────────── 寄存器地址（不引 CMSIS，避免多一个依赖）─────────── */
/* TODO：填你芯片的基址与偏移。范本见 controller/stm32f4/stm32f4_gpio_ll.c。 */

/* ─────────── 桩实现（逐条替换为真实寄存器操作）─────────── */

static int skel_set_dir(void *hw, uint16_t pin, uint8_t out)
{
    (void)hw; (void)pin; (void)out;
    /* Q1：时钟使能了吗？（首次调用时开一次 RCC） */
    /* Q3：写 MODER 后回读确认；读不回来返回 HDF_E_IO */
    return HDF_E_UNSUP;          /* TODO */
}

static int skel_write(void *hw, uint16_t pin, uint8_t level)
{
    (void)hw; (void)pin; (void)level;
    /* Q1：方向必须已设为输出，否则返回 HDF_E_STATE（输入写电平是调用方错误） */
    /* Q4：可 ISR 调用？若不可，由谁保证（core 层在任务上下文调用） */
    return HDF_E_UNSUP;          /* TODO */
}

static int skel_read(void *hw, uint16_t pin, uint8_t *level)
{
    (void)hw; (void)pin; (void)level;
    if (level == NULL) return HDF_E_INVAL;
    /* Q1：方向无关，但时钟必须已使能 */
    return HDF_E_UNSUP;          /* TODO */
}

static int skel_set_pull(void *hw, uint16_t pin, uint8_t pull)
{
    (void)hw; (void)pin; (void)pull;
    /* Q1：仅当 HDF_GPIO_CAP_PULL 声明时才可能被调用 */
    return HDF_E_UNSUP;          /* TODO */
}

static const gpio_ll_ops_t g_skel_ll = {
    .set_dir  = skel_set_dir,
    .write    = skel_write,
    .read     = skel_read,
    .set_pull = skel_set_pull,
    .caps     = 0u,              /* TODO：按实际支持填 HDF_GPIO_CAP_*；未实现 = 0 */
};

int hdf_skel_gpio_init(void)
{
    /* 只绑 LL，不 reset 状态——否则"先注入再 hdf_init"的用例会被悄悄清空 */
    return hdf_gpio_set_ll(&g_skel_ll, NULL);
}
