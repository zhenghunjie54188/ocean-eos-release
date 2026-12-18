/* demo_abilities.h —— demo 应用的五个 Ability + 启动期辅助 */

#ifndef DEMO_ABILITIES_H
#define DEMO_ABILITIES_H

#include <stdint.h>

#include "fnd_ability.h"

/** @brief V0.9 D-7：登记六个组件的 AUTO 服务描述符（EARLY 钩子，只登记不初始化） */
int demo_components_register(void);

/** @brief 注册 heartbeat / led / diag / sensor / persist 五个 Ability（必须在 run_all 之前调用） */
int demo_abilities_register(void);

/** @brief 统计到的心跳次数（供验收断言"事件链真的跑起来了"） */
uint32_t demo_diag_heartbeats(void);

/** @brief LED 实际翻转次数（证明"角色 → ops → 引脚"这条链真的通） */
uint32_t demo_led_toggles(void);

/** @brief 采样次数与告警次数（无传感器角色时恒为 0） */
uint32_t demo_sensor_samples(void);
uint32_t demo_sensor_alarms(void);

/** @brief 本次的启动序号（T3：ability → kv → config → storage 全链路） */
uint32_t demo_boots(void);
/** @brief 启动计数是否真的落盘了（0 = 无存储，仅本次有效） */
int demo_boots_persistent(void);

const fnd_ability_t *demo_ability_persist(void);

/** @brief 启动日志组件并接 stdout（注册到 FND_INIT_SERVICE） */
int demo_log_init(void);

/** @brief V0.8：登记走业务框架层的 App（app.demo） */
int demo_fw_register(void);
/** @brief launcher_start_all（注册到 FND_INIT_ABILITY） */
int demo_fw_start(void);
/** @brief 停止并销毁框架 App */
void demo_fw_stop(void);
/** @brief 框架 App 收到的心跳数（证明 ctx 订阅链通了） */
uint32_t demo_fw_beats(void);

#endif /* DEMO_ABILITIES_H */
