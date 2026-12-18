/*
 * demo_components.c —— 六组件服务描述符登记（V0.9 / D-7 迁 SAMGR AUTO 编排）
 *
 * 为什么单独一个文件：
 *   D-7 以前组件在自己的 xxx_init() 里 `samgr_register_ready`（init 即 READY），
 *   阶段（SERVICE/DEVICE/READY）与 deps 对它们不生效。迁 AUTO 后必须先把描述符
 *   **只登记（REGISTERED）**，再由 samgr_run_stage 按阶段调 on_start 真正初始化。
 *   登记点放在 app 启动链的 EARLY 钩子（比 SERVICE 阶段早），且只登记不初始化。
 *
 * 裁剪兼容：组件是否被选配由 resolve_components.py 生成的 config_components.h
 *   决定（CONFIG_COMP_<NAME>）。裁剪档里未选组件不会引用到它的 register 符号。
 *
 * 实际启动顺序（由 eoslib/子系统与分组常量决定）：
 *   SERVICE : log（deps base）
 *   DEVICE  : kv / fs / net（deps devmgr）
 *   READY   : proto / ota（ota deps devmgr）
 * 任一组件在本板缺硬件（如无 storage.main）→ on_start 失败 → 该服务 FAULT，
 *   不拖垮其它阶段（samgr_run_stage 记录 worst 返回，调用方忽略降级）。
 */

#include <stddef.h>

#include "config_components.h"      /* 生成物：CONFIG_COMP_<NAME> */
#include "samgr.h"

#include "demo_abilities.h"

#ifdef CONFIG_COMP_LOG
extern int log_register(void);
#endif
#ifdef CONFIG_COMP_KV
extern int kv_register(void);
#endif
#ifdef CONFIG_COMP_FS
extern int fs_register(void);
#endif
#ifdef CONFIG_COMP_OTA
extern int ota_register(void);
#endif
#ifdef CONFIG_COMP_PROTO
extern int proto_register(void);
#endif
#ifdef CONFIG_COMP_NET
extern int net_register(void);
#endif

int demo_components_register(void)
{
    int rc;

#ifdef CONFIG_COMP_LOG
    rc = log_register();
    if (rc != FND_OK) return rc;
#endif
#ifdef CONFIG_COMP_KV
    rc = kv_register();
    if (rc != FND_OK) return rc;
#endif
#ifdef CONFIG_COMP_FS
    rc = fs_register();
    if (rc != FND_OK) return rc;
#endif
#ifdef CONFIG_COMP_OTA
    rc = ota_register();
    if (rc != FND_OK) return rc;
#endif
#ifdef CONFIG_COMP_PROTO
    rc = proto_register();
    if (rc != FND_OK) return rc;
#endif
#ifdef CONFIG_COMP_NET
    rc = net_register();
    if (rc != FND_OK) return rc;
#endif
    (void)rc;
    return FND_OK;
}
