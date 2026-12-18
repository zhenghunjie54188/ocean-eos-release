# framework —— 业务框架层（V0.8）

> 文档里叫「业务框架层」，代码里按行业标准用模块名：`framework/`。

## 组成

| 模块 | 头文件 | 实现 | 职责 |
|---|---|---|---|
| ability | `include/ability.h` | 既有 `foundation/src/ability_mgr.c` | 能力单元（re-export `fnd_ability`） |
| app / ctx | `include/app.h` | 既有 `app_model.c` + `src/ctx_ext.c` | App 编排 + 带归属订阅 / 配置 / 能力位 |
| want | `include/want.h` | `src/want.c` | 同步点名 + 异步队列（线程/深度可配） |
| launcher | `include/launcher.h` | `src/launcher.c` | 按 priority 拉起 / 失败隔离 / DEGRADED / restart / stats |
| svc | `include/svc.h` | `src/svc.c` | 框架对下唯一入口：查找 + iface/caps 校验 + 缓存失效 |
| 聚合 | `include/framework.h` | `src/framework.c` | `FRAMEWORK_API_VERSION` + `framework_version/dump` |

## 约束

- **不注册 SA ID**，不是新服务层；只做消费者 + 编排者。
- 只 include `framework/include/*`、`foundation/include/*` 公共头与 KAL 公共契约（`check_deps.py` L4 强制）。
- 全部 API 带 `@pre/@post/@isr`（`tools/check_api.py` 强制）；公共头 `-std=c99 -pedantic -Wall` 无告警（`tools/check_c99.py`）。
- 静态内存，无 `malloc`；容量由 `FRAMEWORK_WANT_*` / `SVC_MAX` / `FND_APP_*` 宏控制。
- 可裁剪：`EOS_FRAMEWORK` 默认跟随 `EOS_APP_DEMO`；关闭时整个目录不参与构建。
