/**
 * @file fnd_boot.h
 * @brief 启动胶水（把各层按顺序接起来）
 * @ingroup group_fnd_core
 */

/*
 * fnd_boot.h —— 启动胶水（把各层按顺序接起来）
 *
 * 为什么需要它：
 *   应用层既不能 include hdf/（R3），也不能 include osal/（R3）。
 *   但"初始化设备"和"睡一会儿"这两件事总得有人做，于是集中到这一层：
 *   应用只调 fnd_boot_* 与 fnd_sleep_ms，规则不破。
 */

#ifndef FND_BOOT_H
#define FND_BOOT_H

#include <stdint.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 服务/事件总线就绪（FND_INIT_SERVICE 级钩子） */
int fnd_boot_core(void);

/** @brief 调 hdf_init() 按 init_level 挂载设备（FND_INIT_DEVICE 级钩子） */
int fnd_boot_devices(void);

/** @brief 打印启动总结：服务/设备/线程栈总量（FND_INIT_READY 级钩子） */
int fnd_boot_summary(void);

/* 把既有基础服务（runtime/config/event/base/devmgr）登记进 SAMGR。
 * 幂等；fnd_boot_summary 会调一次，应用也可显式调。 */
int fnd_services_register(void);

/** @brief 常驻示例模式查询（V0.9 / V9-2）。
 *  默认（weak 实现）返回 0：demo 跑完收尾并打印 demo done（native/ARM QEMU 判据不变）。
 *  端口/宿主提供强定义返回 1 时（ESP32-S3 IDF 宿主），demo 不销毁服务，进入常驻循环
 *  （周期打印心跳/栈水位，供长稳与上板验收）。
 *  @pre  无
 *  @post 返回 0 或 1，无副作用（不阻塞、不分配）
 *  @isr  允许（纯读） */
int fnd_boot_resident_requested(void);

/** @brief 启动调度器（osal_start）。
 *  freertos 下不返回（vTaskStartScheduler 接管）；native/zephyr 下立即返回。
 *  必须在 fnd_lifecycle_run_all() 之后调用：那时所有任务已创建、设备已挂载，
 *  调度器一启动它们就开始跑。 */
void fnd_boot_scheduler(void);

/** @brief 记录启动耗时基准（G-4 / C6）。在 main 入口、任何初始化之前调用一次；
 *         fnd_boot_summary 的 [boot] t_ms 即为从该时刻到 summary 的毫秒数。
 *         freertos 调度器前用 DWT 周期计数，native 用单调时钟。 */
void fnd_boot_time_mark(void);

/** @brief 自启动基准点（fnd_boot_time_mark）到当前的毫秒数（V0.9 三性 / V9-6）。
 *         未打点时退回 osal_time_ms()（此刻调度器前为 0，不假装有数）。
 *         实现只读单调时钟 / 周期计数；launcher_dump 首行用它统计启动耗时。
 *  @pre  无
 *  @post 返回非负毫秒数；无副作用、不分配、不阻塞
 *  @isr  禁止（读 osal_time_us；调用方限定任务/启动上下文） */
uint32_t fnd_boot_elapsed_ms(void);

/** @brief 启动期日志：vsnprintf + _write 直写，不经过 FILE 缓冲。
 *  nano newlib 下 stdout 是带缓冲的，而 setvbuf/fflush 在 nano 里不可靠，
 *  导致 printf 的字一直躺在缓冲区里、串口一个字都看不到（[clock] WARN 用
 *  直写所以能出，printf 出不了）。这里绕开 stdio，直接走 _write。 */
void fnd_printf(const char *fmt, ...);

/** @brief 毫秒级等待；应用层唯一的等待入口，避免 include osal/ */
void fnd_sleep_ms(uint32_t ms);

#ifdef __cplusplus
}
#endif

#endif /* FND_BOOT_H */
