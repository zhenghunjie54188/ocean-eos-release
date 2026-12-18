/**
 * @file security.h
 * @brief 支撑模块：断言策略 / 栈保护 / MPU 钩子（内核子系统 support/）
 * @ingroup group_kernel
 */

/*
 * security.h —— 支撑模块：断言策略 / 栈保护 / MPU 钩子（内核子系统 support/）
 *
 * OH 没有对应目录，这是本方案的扩展（§4.1）。放这里的判据：
 * "全层级通用、但不属于任何一层"的东西 —— 断言策略是典型：谁都可以断言，
 * 但"断言之后怎么办"是产品与安全等级决定的，不能散在各层。
 *
 * V0.5 只到"钩子 + 开关"（Q-V5-1）：MPU 配置涉及芯片相关寄存器，放 V0.6，
 * 否则 support/ 会变成第二个 arch/。
 */

#ifndef EOS_SECURITY_H
#define EOS_SECURITY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 断言策略（由产品在链接期覆盖 eos_assert_policy 提供）：
 *   halt  1 = 断言后停机（开发/安全等级高）；0 = 记录后继续（仅限非安全关键路径）
 *   print 1 = 打印位置与表达式
 * 默认 {halt=1, print=1} —— 宁可停机也不要带着错误状态跑下去。
 */
typedef struct {
    uint8_t halt;
    uint8_t print;
} eos_assert_policy_t;

const eos_assert_policy_t *eos_assert_policy(void);

/*
 * 栈保护：栈底魔数（4 B）。
 *   arm()   在栈底写魔数；port 创建线程时可调用（V0.6 接入各 port）
 *   check() 返回 EOS_STACK_OK 表示完好；EOS_STACK_UNARMED 表示没 arm 过
 *           （**不等于**完好，调用方不得把两者混为一谈）；EOS_STACK_CLOBBERED 表示被踩
 * 先定契约再实现，是为了避免四个 port 各写一套魔数。
 */
#define EOS_STACK_OK         0
#define EOS_STACK_UNARMED    1
#define EOS_STACK_CLOBBERED (-1)

int eos_stack_guard_arm(void *stack_mem, uint32_t stack_bytes);
int eos_stack_guard_check(const void *stack_mem, uint32_t stack_bytes);

#ifdef __cplusplus
}
#endif

#endif /* EOS_SECURITY_H */
