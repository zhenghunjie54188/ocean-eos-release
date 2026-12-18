/**
 * @file fnd_topics.h
 * @brief 事件 topic 集中定义（架构 09 §3.2 的缺口）
 * @ingroup group_fnd_svc
 */

/*
 * fnd_topics.h —— 事件 topic 集中定义（架构 09 §3.2 的缺口）
 *
 * 为什么不用字符串 hash：
 *   一边写 "temp.alarm"、另一边写 "tempalarm"，编译期无错、运行期静默失效，
 *   属于最难查的一类问题。用枚举：拼错编译报错、可 grep、可生成文档、无碰撞。
 *
 * 编码规则：0x<域><序号>，域占高字节，便于按域过滤与阅读。
 *   0x01xx 网络    0x02xx 传感器    0x03xx 升级    0x04xx 系统
 */

#ifndef FND_TOPICS_H
#define FND_TOPICS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FND_TOPIC_NONE          = 0x0000,

    /* 网络域 */
    FND_TOPIC_NET_READY     = 0x0101,
    FND_TOPIC_NET_LOST      = 0x0102,
    FND_TOPIC_NET_ERROR     = 0x0103,

    /* 传感器域 */
    FND_TOPIC_SENSOR_SAMPLE = 0x0201,
    FND_TOPIC_TEMP_ALARM    = 0x0202,

    /* 升级域 */
    FND_TOPIC_OTA_PROGRESS  = 0x0301,
    FND_TOPIC_OTA_DONE      = 0x0302,

    /* 系统域 */
    FND_TOPIC_SYS_READY     = 0x0401,
    FND_TOPIC_SYS_HEARTBEAT = 0x0402,
    FND_TOPIC_SYS_TICK      = 0x0403,

    FND_TOPIC_MAX           = 0xFFFF
} fnd_topic_t;

#ifdef __cplusplus
}
#endif

#endif /* FND_TOPICS_H */
