/**
 * @file backtrace.h
 * @brief 栈回溯（kernel/components/backtrace）
 * @ingroup group_kernel
 */

/*
 * backtrace.h —— 栈回溯（kernel/components/backtrace）
 *
 * 与 ext/diag 共用：diag 决定"何时取"，这里决定"怎么取"。
 *
 * 方法：帧指针链（fp）。前提是编译时 -fno-omit-frame-pointer；ARM 上由
 * AAPCS 的 r11 链提供。V0.6（W2）起该选项只对本 TU 生效（CMake 里按源文件加），
 * 不再依赖"全局碰巧没被优化掉"。**不做**符号化（那需要 ELF 与 addr2line，属上位机）。
 *
 * 已知限制，写在头文件里而不是注释里：
 *   - 优化到 -O2 且省略帧指针时，深度可能只有 1（V0.6 已加 -fno-omit-frame-pointer 缓解）
 *   - 栈被踩坏时 fp 链可能指向非法地址；调用方应在故障路径下限制深度
 *
 * 扫栈兜底（V0.6 / W2）：eos_backtrace_capture_scan 在已知栈区间内扫"像返回地址"
 * 的对齐值，用于 fp 链损坏（HardFault）的现场。它是**启发式**，可能误报，
 * 只作诊断参考、不作精确栈回溯；R3 口径：-O0/-Og 可靠，-O2 退化为"仅当前帧"。
 */

#ifndef EOS_BACKTRACE_H
#define EOS_BACKTRACE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 返回实际取到的帧数（<= max）。frames 为返回地址，非符号。 */
uint32_t eos_backtrace_capture(uint32_t *frames, uint32_t max);

/*
 * 扫栈兜底：在 [stack_lo, stack_hi) 内扫对齐的、非零的、单调递增的 32 位值，
 * 把它们当作候选返回地址收进 frames。调用方负责给出真实栈边界（如任务栈基址
 * 与当前 SP）。返回候选数（<= max）。
 * 注意：不校验地址是否真的落在代码段，因此可能含误报；仅诊断用。
 */
uint32_t eos_backtrace_capture_scan(uint32_t *frames, uint32_t max,
                                    const uint32_t *stack_lo, const uint32_t *stack_hi);

#ifdef __cplusplus
}
#endif

#endif /* EOS_BACKTRACE_H */
