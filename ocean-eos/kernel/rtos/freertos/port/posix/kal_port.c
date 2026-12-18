/*
 * kal_port.c —— freertos_posix 端口薄壳（V0.1 T1，V0.5 随 KAL 拆分更新）
 *
 * 目的：在**无硬件**条件下运行真实 FreeRTOS 内核，把 B3（port 一致性）从 50%
 * 补到 100%。跑的是同一份内核 + 同一份实现，只是把 Cortex-M 的 port 换成
 * FreeRTOS 自带的 POSIX 端口（pthread + SIGALRM）。
 *
 * 为什么是"#include 薄壳"而不是第二份实现：
 *   架构相关的只有 ipsr_read() 一处。复制一份等于让两个 port 从此各自演化，
 *   那样 T1 验的就是"复制版"而不是"上板那份"，验证即失效。
 *
 * V0.5：KAL 实现已按能力域拆成 5 个 TU（同目录 ../../kal/kal_{caps,thread,sync,ipc,time}.c）。
 * 这里按同样顺序把它们拉进同一个翻译单元 —— 与上板目标是同一批源文件、同一份代码，
 * 差别只有 FreeRTOSConfig.h 走哪个目录（见 cmake/freertos_posix.cmake）。
 *
 * 已知能力缺口（必须显式记录，不允许静默）：
 *   - ISR 唤醒：POSIX 端口没有 vPortGenerateSimulatedInterrupt，osal_in_isr() 恒为 0，
 *     该用例只能 SKIP。上板那份仍未被验证。
 */

#include "../../kal/kal_util.c"   /* 跨域 helper：唯一一份实现 */
#include "../../kal/kal_caps.c"
#include "../../kal/kal_thread.c"
#include "../../kal/kal_sync.c"
#include "../../kal/kal_ipc.c"
#include "../../kal/kal_time.c"
