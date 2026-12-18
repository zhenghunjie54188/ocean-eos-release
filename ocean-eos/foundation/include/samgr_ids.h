/**
 * @file samgr_ids.h
 * @brief 系统服务的唯一标识（SA ID）
 * @ingroup group_fnd_core
 */

/*
 * samgr_ids.h —— 系统服务的唯一标识（SA ID）
 *
 * 为什么集中在一个头里：
 *   服务之间靠 ID 互相找，如果 ID 散落在各组件里，迟早撞号。
 *   集中定义 + 分段，是 SAMGR 这一层能机械校验的前提（check_substems.py 会查）。
 *
 * 为什么是 uint16 而不是字符串：
 *   24 个槽位线性字符串比较在 ISR 里是不可接受的；ID 查找是一次整数比较。
 *   名字仍然保留，但只用于日志与调试，不参与查找。
 *
 * 分段规则：
 *   0x00xx  核心底座（不可裁剪）
 *   0x01xx  基础运行
 *   0x02xx  硬件服务
 *   0x03xx  增强软件（含分布式）
 *
 * 新增服务：先在本文件占一段 ID，再到 subsystems/ 下的 json 里登记所属集，
 * 否则 check_substems.py 会报"ID 未登记"。
 */

#ifndef SAMGR_IDS_H
#define SAMGR_IDS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================ 0x00xx 核心底座 ============================ */
#define SA_ID_SAMGR        0x0001   /* 服务管理器自身：**不注册**，保留位防撞号。
                                     * samgr_get(SA_ID_SAMGR) 恒返回 NULL —— 它没有 iface，
                                     * 注册了也只能查到 NULL。查 SAMGR 状态请用
                                     * samgr_count() / samgr_capacity() / samgr_state()。 */
#define SA_ID_IPC          0x0002   /* 本地调用与消息通道 */
#define SA_ID_BASE         0x0003   /* 错误码 / 能力位 / 工具集 */

/* ============================ 0x01xx 基础运行 ============================ */
#define SA_ID_LOGR         0x0101
#define SA_ID_CONFIG       0x0102
#define SA_ID_EVENT        0x0103
#define SA_ID_RUNTIME      0x0104

/* ============================ 0x02xx 硬件服务 ============================ */
#define SA_ID_DEVMGR       0x0201
#define SA_ID_SENSOR       0x0202
#define SA_ID_NET          0x0203

/* ============================ 0x03xx 增强软件 ============================ */
#define SA_ID_FS           0x0301
#define SA_ID_KV           0x0302
#define SA_ID_OTA          0x0303
#define SA_ID_PROTO        0x0304
#define SA_ID_GUI          0x0305
#define SA_ID_AUDIO        0x0306   /* V0.8 新增：音频子系统 */
#define SA_ID_DIST         0x0310

/* 区间上界（校验用，改分段时一起改） */
#define SA_ID_SEG_CORE_HI  0x00FF
#define SA_ID_SEG_RUN_HI   0x01FF
#define SA_ID_SEG_HW_HI    0x02FF
#define SA_ID_SEG_EXT_HI   0x03FF

#ifdef __cplusplus
}
#endif

#endif /* SAMGR_IDS_H */
