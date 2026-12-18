/*
 * samgr_internal.h —— samgr.c 与 samgr_lookup.c 之间的私有契约（不对外）
 *
 * 拆分原因（V0.7 §8 输入 + V0.8 D-6）：samgr.c 原 496/500 行，加多订阅者
 * 与元信息查询后会顶线。按职责把「查找/等待」一族切到 samgr_lookup.c，
 * 本头只放两张文件共享的槽位表与临界区约定。
 */

#ifndef SAMGR_INTERNAL_H
#define SAMGR_INTERNAL_H

#include <stdint.h>

#include "samgr.h"

typedef struct {
    samgr_sa_desc_t desc;
    samgr_state_t   state;
    uint8_t         used;
    uint8_t         restart_cnt;
    uint32_t        restart_ms;     /* 本窗口第一次 restart 的时间 */
} sa_slot_t;

extern sa_slot_t g_sas[SAMGR_MAX];
extern uint32_t  g_count;

/* 以下函数调用者必须已持临界区 */
sa_slot_t *samgr__find_by_id(samgr_id_t id);
sa_slot_t *samgr__find_by_name(const char *name, const char *iface_type);

int  samgr__ensure_sem(void);
int  samgr__sem_wait(uint64_t timeout_us);
void samgr__sem_post(void);

#endif /* SAMGR_INTERNAL_H */
