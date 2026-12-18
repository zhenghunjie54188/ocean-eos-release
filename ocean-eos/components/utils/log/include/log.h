/**
 * @file log.h
 * @brief 日志组件
 * @ingroup group_comp_log
 */

/*
 * log.h —— 日志组件
 *
 * 唯一硬要求（10-MVP实施计划 §4.4.1）：**不能因为日志把系统卡死，但 ERROR 不能丢**。
 *
 * 策略（D5 定稿）：
 *   1. 格式化到栈上 128 字节缓冲，不碰堆
 *   2. 投递到环形缓冲，带 10 ms 超时——调用者不能被日志无限阻塞
 *   3. 超时后按级别处理：
 *        ERROR  永不丢：同步直写后端（忙等有上界）；后端也不可用则计入 fatal
 *        WARN   挤掉最旧的一条；没有可挤的就丢本条并计数
 *        INFO   丢本条并计数
 *        DEBUG  水位 >= 75% 就丢，给 WARN/ERROR 提前让路
 *   4. 丢一条就计一次数：log_get_stat() 能读出"丢了多少、按级别"
 *
 * 与文档的偏差（有意为之）：
 *   文档写环形缓冲 512 条。512 × 128 B = 64 KB，占本芯片 128 KB SRAM 的一半，
 *   不可接受。默认改为 32 条（约 4.3 KB），并做成 bundle.json 的可配项。
 */

#ifndef LOG_H
#define LOG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LOG_OK          0
#define LOG_E_ARG     (-1)
#define LOG_E_STATE   (-2)
#define LOG_E_NOMEM   (-3)

/* 级别数值越大越啰嗦；min_level 以上的才会被处理 */
typedef enum {
    LOG_LVL_NONE  = 0,
    LOG_LVL_ERROR = 1,
    LOG_LVL_WARN  = 2,
    LOG_LVL_INFO  = 3,
    LOG_LVL_DEBUG = 4
} log_level_t;

#ifndef LOG_MSG_MAX
#define LOG_MSG_MAX 120u        /* 单条正文上限（不含 tag 与级别前缀） */
#endif

#ifndef LOG_RING_DEPTH
#define LOG_RING_DEPTH 32u      /* 32 × 约 128 B = 4.3 KB */
#endif

/* 后端：把一段文本送出去（UART / stdout / 内存环）。返回写的字节数，<0 表示失败 */
typedef int (*log_sink_fn)(const char *buf, size_t len);

typedef struct {
    uint32_t total;          /* 成功入队的条数 */
    uint32_t dropped_info;
    uint32_t dropped_debug;
    uint32_t dropped_warn;   /* 想挤但没得挤 */
    uint32_t evicted;        /* WARN 挤掉的条数 */
    uint32_t fatal;          /* ERROR 连直写都失败 */
    uint32_t now;
} log_stat_t;

/**
 * @brief      初始化并启动后台输出线程
 * @param[in]  min_level  最低处理级别（如 LOG_LVL_INFO 时 DEBUG 直接丢弃）
 * @note       任务上下文调用；内部用 fnd_task_spawn，线程计入统一栈预算
 */
int log_init(log_level_t min_level);

/**
 * @brief      测试用：不启动后台线程，由调用方 log_flush() 驱动
 * @note       生产代码不要用这个 —— 没有线程意味着日志会堆积到丢弃
 */
int log_init_ex(log_level_t min_level, uint8_t start_thread);

/** @brief 运行时调整级别（例如现场用命令打开 DEBUG） */
void log_set_level(log_level_t min_level);
log_level_t log_get_level(void);

/** @brief 注入后端；NULL 表示丢弃（不崩，计数照常） */
void log_set_sink(log_sink_fn fn);

/**
 * @brief      写一条日志
 * @return     0 = 已入队或已直写；负值 = 被丢弃（见 log_stat_t）
 * @note       任务上下文；**不要在 ISR 里调用**（会尝试取锁）
 */
int log_write(log_level_t lvl, const char *tag, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

#define LOG_ERROR(tag, ...) log_write(LOG_LVL_ERROR, (tag), __VA_ARGS__)
#define LOG_WARN(tag, ...)  log_write(LOG_LVL_WARN,  (tag), __VA_ARGS__)
#define LOG_INFO(tag, ...)  log_write(LOG_LVL_INFO,  (tag), __VA_ARGS__)
#define LOG_DEBUG(tag, ...) log_write(LOG_LVL_DEBUG, (tag), __VA_ARGS__)

/** @brief 把队列里现有的日志同步送出去（测试与关机前用） */
void log_flush(void);

/** @brief 统计快照 */
void log_get_stat(log_stat_t *out);

/** @brief 清空队列与统计（仅单测用） */
void log_reset(void);

/**
 * @brief      接管 HDF 的日志输出（V0.4 W0）
 * @note       把 log_write 包装成 hdf_log_fn 注入给 HDF，使启动期 probe 日志走
 *             本组件（分级、环形缓冲、后端），而不是裸 fprintf(stderr)。
 *             log_init / log_init_ex 成功时自动调用；显式调用只用于单测复位。
 */
void log_attach_hdf(void);

/* ── 服务登记（V0.6 W6 起，V0.7.1 改为 SAMGR）──────────────────────
 * 组件在 log_init 里用 samgr_register_ready 把自己登记成 SA_ID_LOGR，
 * 无头文件依赖方按 ID 取用：
 *   const log_svc_t *svc = samgr_get(SA_ID_LOGR);
 * 裁掉组件时 get 返回 NULL，依赖方可降级，而不是链接失败。 */
#define LOG_SVC_IFACE "log"
typedef struct {
    int  (*init)(log_level_t min_level);
    void (*set_level)(log_level_t min_level);
    void (*get_stat)(log_stat_t *out);
    void (*reset)(void);
} log_svc_t;

#ifdef __cplusplus
}
#endif

#endif /* LOG_H */
