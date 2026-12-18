/**
 * @file cpup.h
 * @brief CPU 占用率（kernel/components/cpup）
 * @ingroup group_kernel
 */

/*
 * cpup.h —— CPU 占用率（kernel/components/cpup）
 *
 * 实现方式按提案 §4.1：DWT CYCCNT（ARM）/ 单调时钟（posix），由 arch/ 提供。
 * 与 osal_thread_stat().cpu_pct_x100 的关系：那个是"某线程"的占用，本模块是
 * "整机"的占用，用来发现"谁都没忙但 CPU 满"这类问题。
 *
 * 只做采样，不做统计窗口：窗口由调用方决定（比如 1 s 采一次）。
 */

#ifndef EOS_CPUP_H
#define EOS_CPUP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void eos_cpup_init(void);

/* 能力位：0 = 本架构无周期计数器，采样恒返回 NOSYS（不要返回 0% —— 那是谎言） */
uint8_t eos_cpup_supported(void);

/*
 * 采样一次：距上次采样的平均占用率（千分比 0..1000）。
 *   eos_cpup_init() 已建立基准，因此首次采样就返回 OSAL_OK
 *   计数器未推进（采样间隔小于计数器分辨率）时返回 OSAL_E_STATE，
 *   且**不消费**已记账周期 —— 清账会让占用率系统性偏低
 *   本架构无周期计数器时返回 OSAL_E_NOSYS（不返回 0%，那是撒谎）
 */
int      eos_cpup_sample(uint16_t *permille);

/* 供 busy 判定使用：累加"已用周期"，用于把驱动/框架里的忙等计入（V0.6 接） */
void     eos_cpup_account(uint32_t cycles);

#ifdef __cplusplus
}
#endif

#endif /* EOS_CPUP_H */
