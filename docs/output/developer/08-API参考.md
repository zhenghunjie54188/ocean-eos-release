# 08-API参考（开发者 API 参考 · V1.0.0）

> **文档信息**
> - 类型：开发指南
> - 状态：现行
> - 适用版本：V1.0.0
> - 最后核对：2026-12-18

> 本文件由 `tools/gen_api_doc.py` 从公共头**自动生成**（请勿手改；改完头文件注释后重跑 `--write`）。
> **对外范围：53 个头 / 283 个函数 / 12 组 / 22 个契约结构体**：① 上层业务 API（业务框架 + Foundation + 组件）；② 驱动子系统 API（HDI 服务契约 + 器件驱动入口）。
> 内核内部（KAL / 内核支撑件）与驱动框架内部项（Host / 注册表 / 装配 / PAL / 驱动侧 OSAL）**不在本文档**；完整公共头集合仍为 75 头 / 429 函数 / 26 组（全量见 `07-接口冻结清单.md`、`tools/api_frozen.txt`）。
> 裁剪后“当前配置还能用哪些 API”用 `./tools/eos api <关键字>` 查（按 `config/project.yaml` 闭包标可用/未启用代价）。

## 0. 怎么查

| 方式 | 用法 | 适合 |
|---|---|---|
| 本文件（离线） | §1 上层 API → §2 驱动 API；按分组 / 头文件找到函数 → 签名 + 说明 + 前置 / 后置 / ISR 标注 | 阅读、评审、随包查阅 |
| `tools/eos api` | `./tools/eos api fnd_config`（只列当前裁剪配置可用项，未启用标代价） | 裁剪后确认能不能用 |
| Doxygen HTML | `bash tools/check_all.sh` 第 6 步 → `build/doxygen/html/index.html` | 带跳转的浏览器阅读 |

**只写两样东西**：业务逻辑（Application / Component）+ 设备驱动（Device Driver）；内核、总线控制器、调度、服务发现都由框架提供。

| 你要写 | 用哪类 API | 看哪一节 | 入口 |
|---|---|---|---|
| 业务逻辑（`apps/<名>/`、组件） | 上层业务 API | §1 | `#include "eos.h"`（聚合版本 / 错误码 / 启动 / 生命周期 / samgr / framework） |
| 设备驱动（`driver/peripheral/<器件>.c`） | 驱动子系统 API | §2 | `#include "driver_framework.h"`（含全部 HDI 服务契约） |

**边界（R3）**：业务层**不得** include `kernel/`、`driver/`；驱动层只依赖 HDI 服务契约（`*_ops_t`），不碰控制器寄存器。移植新 MCU（实现 `*_ll_ops_t`）不在本文档范围，见 `02-移植指南.md`。

## 1. 上层业务 API（应用 / 组件开发）

**写法 5 步**（样板见 `apps/demo`）：

| 步 | 动作 | API |
|---|---|---|
| 1 | 启动入口 | `fnd_lifecycle_register(...)` 注册阶段 → `fnd_lifecycle_run_all()` → `fnd_boot_scheduler()` |
| 2 | 业务单元 | `fnd_ability_t { on_create; on_destroy; }`，按角色 `fnd_app_get(NULL, "led.status")` 取依赖 |
| 3 | 事件 / 定时 | `fnd_event_subscribe` / `fnd_event_publish` / `fnd_timer_create` |
| 4 | 配置 / 日志 / 存储 | `fnd_config_*` / `log.h` / `kv_*` |
| 5 | 裁剪 | `config/project.yaml`（`subsystems:` + `members:` + `components:`） |

> 版本 / 错误码 / 启动 / 生命周期 / 服务管理（samgr）/ framework 的公共头都在 `group_fnd_core` 内（`eos.h` 已聚合）。
> 各组“可用条件”说明裁剪到哪些子系统 / 组件后可见。

### 1.1 分组总览

| 分组 | 说明 | 可用条件 | 头文件 | 函数 |
|---|---|---|---:|---:|
| [`group_fnd_core`](#group_fnd_core) | Foundation · 核心底座（samgr/ipc/task/err/ca… | 需启用子系统集 `core-base` | 12 | 82 |
| [`group_fnd_svc`](#group_fnd_svc) | Foundation · 基础运行服务（timer/config/event） | 需启用子系统集 `runtime` | 5 | 25 |
| [`group_fnd_hw`](#group_fnd_hw) | Foundation · 硬件服务（devmgr/devio/net/sens… | 需启用子系统集 `hardware` | 4 | 31 |
| [`group_fnd_enh`](#group_fnd_enh) | Foundation · 增强服务（gui/audio/dist） | 需启用子系统集 `enhanced` | 4 | 48 |
| [`group_framework`](#group_framework) | 业务框架层（ability/app/want/launcher/svc） | 需业务框架层（`app=demo`，`EOS_FRAMEWORK=1`） | 7 | 27 |
| [`group_comp_log`](#group_comp_log) | 组件 · log（分级日志） | 需启用组件 `log` | 1 | 9 |
| [`group_comp_kv`](#group_comp_kv) | 组件 · kv（键值存储） | 需启用组件 `kv` | 1 | 13 |
| [`group_comp_fs`](#group_comp_fs) | 组件 · fs（文件系统） | 需启用组件 `fs` | 1 | 17 |
| [`group_comp_proto`](#group_comp_proto) | 组件 · proto（协议帧） | 需启用组件 `proto` | 1 | 5 |
| [`group_comp_ota`](#group_comp_ota) | 组件 · ota（升级） | 需启用组件 `ota` | 1 | 12 |
| [`group_comp_net`](#group_comp_net) | 组件 · net（lwIP 适配） | 需启用组件 `net` | 1 | 4 |

### 1.2 分组详细参考

### group_fnd_core

**Foundation · 核心底座（samgr/ipc/task/err/cap/ability）** · 可用条件：需启用子系统集 `core-base`

#### `foundation/include/eos_subsys.h`

子系统集开关（编译期裁剪）

- （本头仅类型 / 宏 / 常量声明，无函数原型）

#### `foundation/include/eos_version.h`

版本与 API/ABI 号（单源：仓库根 VERSION，由 CMake 注入 EOS_VERSION_STR）

```c
const char *eos_version(void)
```
- 说明：返回固件版本字符串（单源 VERSION，如 "0.9.0"，不含前缀 V）。
- @pre 无 · @post 返回静态常量字符串（程序生命周期内有效，不释放） · @isr 允许（只读常量） 上下文：任意

```c
uint32_t eos_api_version(void)
```
- 说明：返回公共 API 契约版本（EOS_API_VERSION）。
- @pre 无 · @post 返回正整数常量（当前 1） · @isr 允许（只读常量） 上下文：任意


#### `foundation/include/fnd_ability.h`

Ability 运行时（06）

```c
int fnd_ability_register(const fnd_ability_t *ab)
```
- 说明：注册 Ability。
- @pre ab/ab->name 非 NULL；on_create/on_start 非 NULL · @post 成功占用槽位并置 IDLE；重名返回 FND_E_STATE；表满返回 FND_E_FULL · @isr 禁止 上下文：任务上下文

```c
int fnd_ability_start_all(void)
```
- 说明：依次 create + start 所有已注册 Ability。
- @pre 无 · @post 每个 Ability 独立推进；返回首个失败码（全部成功为 FND_OK） · @isr 禁止 上下文：任务上下文

```c
int fnd_ability_start(const char *name)
```
- 说明：按名字启动单个 Ability（A3 的验证入口）。
- @pre name 非 NULL · @post 成功置 RUNNING；找不到返回 FND_E_NOOPS；状态不允许返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int fnd_ability_stop(const char *name)
```
- 说明：按名字停止单个 Ability。
- @pre name 非 NULL · @post RUNNING/FAILED 均可落到 STOPPED（FAILED 需先 stop 才能重试） · @isr 禁止 上下文：任务上下文

```c
void fnd_ability_destroy_all(void)
```
- 说明：停止并销毁全部。
- @pre 无 · @post 所有 Ability 进入 DESTROYED（不可复活） · @isr 禁止 上下文：任务上下文

```c
int fnd_ability_state(const char *name, fnd_ab_state_t *out)
```
- 说明：查询状态。
- @pre out 非 NULL；name 非 NULL · @post 成功写入状态并返回 FND_OK；找不到返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
int fnd_ability_last_err(const char *name, int32_t *out)
```
- 说明：取最近一次失败的回调返回值（on_create / on_start 的原始 rc）
- @pre out 非 NULL · @post 成功写入最后错误码 · @isr 禁止

```c
uint32_t fnd_ability_dump(char *buf, size_t cap)
```
- 说明：把所有 Ability 的 名字/状态/错误码 写成多行文本（诊断用）
- @pre buf 非 NULL 且 cap > 0 · @post 写入 `name STATE err=N\n` 行文本（成功时） · @isr 禁止

```c
const char *fnd_ability_state_name(fnd_ab_state_t st)
```
- 说明：状态枚举转字符串（dump 与日志共用，避免两处各写一份映射）。
- @pre 无 · @post 返回静态字符串，未知值返回 "?" · @isr 允许（只读常量） 上下文：任意

```c
uint32_t fnd_ability_count(void)
```
- 说明：已注册数量。
- @pre 无 · @post 返回已注册 Ability 数 · @isr 允许（只读计数） 上下文：任意

```c
uint32_t fnd_ability_running(void)
```
- 说明：处于 RUNNING 的数量。
- @pre 无 · @post 返回 RUNNING 状态数量 · @isr 禁止 上下文：任务上下文

```c
void fnd_ability_reset(void)
```
- 说明：清空注册表。
- @pre 无 · @post 注册表清空（仅单测用） · @isr 禁止 上下文：任务上下文（单测）


#### `foundation/include/fnd_app.h`

应用编程模型（V0.6 / W7，V0.8 接入 launcher）

```c
int fnd_app_register(const fnd_app_desc_t *desc)
```
- 说明：登记一个应用。
- @pre desc/desc->name/desc->ops 非 NULL · @post 成功占用槽位并置 IDLE；重名返回 FND_E_STATE；表满返回 FND_E_NOMEM · @isr 禁止 上下文：任务上下文

```c
int fnd_app_start_all(void)
```
- 说明：按优先级顺序 create + start 全部应用；任一失败不影响其余。
- @pre 无 · @post 返回首个失败回调的原始返回码（全部成功 FND_OK）；已启动的跳过 · @isr 禁止 上下文：任务上下文

```c
int fnd_app_start_one(const char *name)
```
- 说明：启动单个应用（含 requires 角色检查；缺失时仍 create/start 但标 DEGRADED）。
- @pre name 非 NULL · @post 成功返回 FND_OK；找不到返回 FND_E_NOOPS；回调失败返回其返回码 · @isr 禁止 上下文：任务上下文

```c
int fnd_app_stop_one(const char *name)
```
- 说明：停止单个应用（不销毁）。
- @pre name 非 NULL · @post 已启动则调 on_stop 并置 STOPPED；找不到返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
int fnd_app_destroy_one(const char *name)
```
- 说明：销毁单个应用（已 create 则调 on_destroy 并触发 ctx 释放钩子）。
- @pre name 非 NULL · @post 回到 IDLE；找不到返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
void fnd_app_stop_all(void)
```
- 说明：停止全部应用（不销毁）。
- @pre 无 · @post 已启动的应用调 on_stop 并置 STOPPED · @isr 禁止 上下文：任务上下文

```c
void fnd_app_destroy_all(void)
```
- 说明：销毁全部应用。
- @pre 无 · @post 已创建的应用调 on_destroy 并触发 ctx 释放钩子 · @isr 禁止 上下文：任务上下文

```c
fnd_dev_t fnd_app_get(fnd_app_ctx_t *ctx, const char *role)
```
- 说明：应用内按角色取设备句柄；找不到返回 NULL（依赖方可降级）。
- @pre role 非 NULL · @post 成功返回句柄（+1 引用，用完 fnd_app_put）；失败返回 NULL · @isr 禁止 上下文：任务上下文

```c
int fnd_app_put(fnd_app_ctx_t *ctx, fnd_dev_t dev)
```
- 说明：归还 fnd_app_get 取得的句柄。
- @pre dev 来自 fnd_app_get · @post 引用 -1；成功 FND_OK，参数非法 FND_E_INVAL · @isr 禁止 上下文：任务上下文

```c
int fnd_app_state(const char *name, fnd_app_state_t *out)
```
- 说明：查询单个 App 状态。
- @pre name/out 非 NULL · @post 成功写入状态并返回 FND_OK；找不到返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
int fnd_app_info_at(uint32_t idx, fnd_app_info_t *out)
```
- 说明：按登记顺序枚举第 idx 个 App 的信息（诊断/编排用）。
- @pre out 非 NULL · @post 成功写入并返回 FND_OK；idx 越界返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
void fnd_app_set_ctx_release_hook(fnd_app_ctx_release_fn fn)
```
- 说明：注册 ctx 释放钩子（单槽，后注册覆盖；framework ctx_ext 用）。
- @pre fn 可为 NULL（解除） · @post 每次 App destroy 时以对应 ctx 调用 · @isr 禁止 上下文：任务上下文

```c
uint32_t fnd_app_count(void)
```
- 说明：已登记数量（诊断/测试用）。
- @pre 无 · @post 返回已登记 App 数 · @isr 禁止 上下文：任务上下文

```c
void fnd_app_reset(void)
```
- 说明：清空登记表。
- @pre 无 · @post 登记表清空（仅单测用） · @isr 禁止 上下文：任务上下文（单测）


#### `foundation/include/fnd_boot.h`

启动胶水（把各层按顺序接起来）

```c
int fnd_boot_core(void)
```
- 说明：服务/事件总线就绪（FND_INIT_SERVICE 级钩子）

```c
int fnd_boot_devices(void)
```
- 说明：调 hdf_init() 按 init_level 挂载设备（FND_INIT_DEVICE 级钩子）

```c
int fnd_boot_summary(void)
```
- 说明：打印启动总结：服务/设备/线程栈总量（FND_INIT_READY 级钩子）

```c
int fnd_services_register(void)
```
- 说明：把既有基础服务（runtime/config/event/base/devmgr）登记进 SAMGR。 幂等；fnd_boot_summary 会调一次，应用也可显式调。

```c
int fnd_boot_resident_requested(void)
```
- 说明：常驻示例模式查询（V0.9 / V9-2）。 默认（weak 实现）返回 0：demo 跑完收尾并打印 demo done（native/ARM QEMU 判据不变）。 端口/宿主提供强定义返回 1 时（ESP32-S3 IDF 宿主），demo 不销毁服务，进入常驻循环 （周期打印心跳/栈水位，供长稳与上板验收）。
- @pre 无 · @post 返回 0 或 1，无副作用（不阻塞、不分配） · @isr 允许（纯读）

```c
void fnd_boot_scheduler(void)
```
- 说明：启动调度器（osal_start）。 freertos 下不返回（vTaskStartScheduler 接管）；native/zephyr 下立即返回。 必须在 fnd_lifecycle_run_all() 之后调用：那时所有任务已创建、设备已挂载， 调度器一启动它们就开始跑。

```c
void fnd_boot_time_mark(void)
```
- 说明：记录启动耗时基准（G-4 / C6）。在 main 入口、任何初始化之前调用一次； fnd_boot_summary 的 [boot] t_ms 即为从该时刻到 summary 的毫秒数。 freertos 调度器前用 DWT 周期计数，native 用单调时钟。

```c
uint32_t fnd_boot_elapsed_ms(void)
```
- 说明：自启动基准点（fnd_boot_time_mark）到当前的毫秒数（V0.9 三性 / V9-6）。 未打点时退回 osal_time_ms()（此刻调度器前为 0，不假装有数）。 实现只读单调时钟 / 周期计数；launcher_dump 首行用它统计启动耗时。
- @pre 无 · @post 返回非负毫秒数；无副作用、不分配、不阻塞 · @isr 禁止（读 osal_time_us；调用方限定任务/启动上下文）

```c
void fnd_printf(const char *fmt, ...)
```
- 说明：启动期日志：vsnprintf + _write 直写，不经过 FILE 缓冲。 nano newlib 下 stdout 是带缓冲的，而 setvbuf/fflush 在 nano 里不可靠， 导致 printf 的字一直躺在缓冲区里、串口一个字都看不到（[clock] WARN 用 直写所以能出，printf 出不了）。这里绕开 stdio，直接走 _write。

```c
void fnd_sleep_ms(uint32_t ms)
```
- 说明：毫秒级等待；应用层唯一的等待入口，避免 include osal/


#### `foundation/include/fnd_cap.h`

能力查询（03 §3.6）

```c
int fnd_cap_has(fnd_cap_t cap)
```
- 说明：查询单个能力

```c
int fnd_cap_require(fnd_cap_t cap, const char *why)
```
- 说明：要求某个能力，没有就返回 FND_E_UNSUP

```c
uint32_t fnd_cap_mask(void)
```
- 说明：原始能力位掩码（与 osal_caps() 同值），用于日志与诊断

```c
const char *fnd_cap_name(fnd_cap_t cap)
```
- 说明：能力名（日志用），未知返回 "?"

```c
int fnd_cap_has_role(const char *role)
```
- 说明：─────────── 资源存在性（不产生引用、不初始化）───────────

```c
int fnd_cap_has_service(const char *name, const char *iface)
```
- 说明：服务已注册


#### `foundation/include/fnd_err.h`

Foundation 层错误码（段 -200 .. -299）

- （本头仅类型 / 宏 / 常量声明，无函数原型）

#### `foundation/include/fnd_lifecycle.h`

分层初始化（04 §4.2.4）

```c
int fnd_lifecycle_register(uint8_t level, fnd_init_fn fn, const char *name)
```
- 说明：登记一个初始化钩子；同一 level 内按注册顺序执行

```c
int fnd_lifecycle_run_all(void)
```
- 说明：按 level 从 0 到 FND_INIT_MAX 依次执行；返回第一个"致命"失败码

```c
uint32_t fnd_lifecycle_count(void)
```
- 说明：已登记的钩子数与最近一次执行的 level（诊断用）

```c
int32_t fnd_lifecycle_last_level(void)
```
- 说明：（头文件注释未写）

```c
void fnd_lifecycle_reset(void)
```
- 说明：清空（仅单测用）


#### `foundation/include/fnd_task.h`

统一线程预算（04 §4.2.5）

```c
int fnd_task_spawn(const fnd_task_cfg_t *cfg)
```
- 说明：创建常驻任务；成功 0
- @pre cfg/cfg->fn 非空；prio < OSAL_PRIO_MAX； stack_bytes 为 0 或 <= FND_TASK_STACK_QUOTA · @post 成功占用一个静态槽位并启动；超配额返回 FND_E_INVAL（不静默截断）；槽满返回 FND_E_FULL · @isr 禁止

```c
int fnd_task_get_stat(uint32_t idx, fnd_task_stat_t *out)
```
- 说明：取第 idx 个常驻任务的状态（按槽位顺序，跳过空槽）
- @pre out 非 NULL · @post 成功写入快照并返回 FND_OK；idx 越界返回 FND_E_NOOPS · @isr 禁止（部分端口内部取临界区）

```c
uint32_t fnd_task_dump(char *buf, size_t cap)
```
- 说明：任务栈诊断 dump：每任务一行 `name owner stack free`
- @pre buf 非 NULL 且 cap > 0 · @post 成功写入以 0 结尾文本并返回字节数（不含 0）；cap 不足返回 0，不写半截 · @isr 禁止

```c
uint32_t fnd_task_stack_total(void)
```
- 说明：全部任务的栈总和（字节），用于预算检查

```c
uint32_t fnd_task_count(void)
```
- 说明：当前常驻任务数

```c
uint32_t fnd_task_stack_of_owner(const char *owner)
```
- 说明：按 owner 统计占用的栈（找 RAM 大户用）；找不到返回 0

```c
void fnd_task_reset(void)
```
- 说明：清空统计（不真正杀线程；仅单测用）


#### `foundation/include/ipc.h`

通信子系统（本地调用 + 消息通道）

```c
void *ipc_lookup(samgr_id_t id)
```
- 说明：取服务接口指针。等价于 samgr_get，单独成 API 是为了让调用方看到 "我在做一次跨子系统调用"而不是"我在查表"。

```c
int ipc_ready(samgr_id_t id, uint64_t timeout_us)
```
- 说明：等目标服务就绪

```c
int ipc_set_transport(ipc_send_fn fn)
```
- 说明：注册传输实现。传 NULL 解除。
- @pre fn 必须是静态生命周期的函数；注册后 ipc 不再引用调用方栈 · @post ipc_send 可用 · @isr 禁止

```c
int ipc_transport_ready(void)
```
- 说明：是否已接入传输（诊断用）

```c
int ipc_send(const ipc_msg_t *m)
```
- 说明：发送一条消息。
- @pre m 非空；m->hdr.len <= IPC_PAYLOAD_MAX · @post 已交给传输层（不保证对端已收到） · @isr 允许（只读消息内容，不阻塞）

```c
void ipc_msg_init(ipc_msg_t *m, samgr_id_t src, samgr_id_t dst, uint16_t op, uint16_t seq, const void *payload, uint16_t len)
```
- 说明：填一个消息头（不做发送）。seq 由调用方或 seq_alloc 提供。
- @isr 允许

```c
uint16_t ipc_seq_alloc(void)
```
- 说明：全局序号分配（单调递增，1 起；0 保留为"无序号"）
- @isr 允许


#### `foundation/include/samgr.h`

服务管理器（System Ability Manager）

```c
int samgr_register(const samgr_sa_desc_t *d)
```
- 说明：注册一个服务。
- @pre d->iface 非空；d->name 非空；d->id 为 0 时自动分配（0xF000 起的兼容段） · @post 状态 REGISTERED；AUTO 服务等到 samgr_run_stage 才启动 · @isr 禁止

```c
int samgr_register_ready(const samgr_sa_desc_t *d)
```
- 说明：注册并直接置 READY（不跑 on_start）——"注册即就绪"。 适用于：调用本函数之前底层**早已初始化完毕**、没有独立启动动作可编排的服务 （组件在自身 xxx_init 末尾注册；svc_reg 包的是一批既有函数表）。
- @isr 禁止

```c
void *samgr_get(samgr_id_t id)
```
- 说明：按 ID 取接口。服务未 READY 时返回 NULL（ONDEMAND 会触发懒启动）。
- @isr 禁止（懒启动可能调 on_start）

```c
const void *samgr_get_by_name(const char *name, const char *iface_type)
```
- 说明：兼容查找：按 name + iface_type 取接口（fnd_service_get 的落地）。
- @isr 允许（只读表，临界区极短）

```c
int samgr_wait(samgr_id_t id, uint64_t timeout_us)
```
- 说明：等待服务就绪。
- @pre timeout_us 为 0 表示只查一次；OSAL_WAIT_FOREVER 表示一直等 · @isr 禁止

```c
int samgr_wait_by_name(const char *name, const char *iface_type, uint64_t timeout_us)
```
- 说明：兼容查找 + 等待（fnd_service_wait 的落地）。
- @isr 禁止

```c
samgr_id_t samgr_find_by_cap(uint32_t caps)
```
- 说明：按能力位找一个 READY 的服务（位必须全部满足）。找不到返回 0。
- @isr 允许

```c
int samgr_run_stage(uint8_t stage)
```
- 说明：启动某个阶段的所有 AUTO 服务（按 deps 递归，环检测）。
- @pre 该阶段的 deps 已在前序阶段就绪 · @post 本阶段所有 AUTO 服务进入 READY 或 FAULT · @isr 禁止

```c
int samgr_start(samgr_id_t id)
```
- 说明：显式启动 / 停止 / 重启。 restart 有限次：SAMGR_RESTART_MAX 次 / SAMGR_RESTART_WINDOW_MS，超限直接 FAULT。
- @isr 禁止

```c
int samgr_stop(samgr_id_t id)
```
- 说明：（头文件注释未写）

```c
int samgr_restart(samgr_id_t id)
```
- 说明：（头文件注释未写）

```c
samgr_state_t samgr_state(samgr_id_t id)
```
- 说明：服务状态 / 已注册数 / 容量

```c
uint32_t samgr_count(void)
```
- 说明：（头文件注释未写）

```c
uint32_t samgr_capacity(void)
```
- 说明：（头文件注释未写）

```c
uint32_t samgr_caps(samgr_id_t id)
```
- 说明：服务元信息查询（V0.8：svc 服务对接层用）。
- @pre id 非 0          @post 返回该服务声明值；服务不存在返回 0/NULL · @isr 允许

```c
const char *samgr_iface_type(samgr_id_t id)
```
- 说明：（头文件注释未写）

```c
samgr_id_t samgr_id_by_name(const char *name, const char *iface_type)
```
- 说明：按 name + iface_type 找已登记服务的 ID；iface_type 为 NULL 时只按名匹配。 找不到返回 0。
- @isr 允许

```c
int samgr_subscribe_state(samgr_state_cb_t cb)
```
- 说明：状态变化订阅（V0.8 / D-6：订阅表，容量 SAMGR_STATE_SUBS >= 2）。 重复订阅同一回调幂等返回 FND_OK；表满返回 FND_E_FULL。
- @pre cb 非空；@post 每次状态变化按注册顺序回调（临界区外） · @isr 禁止

```c
void samgr_reset(void)
```
- 说明：清空（仅单测）


#### `foundation/include/samgr_ids.h`

系统服务的唯一标识（SA ID）

- （本头仅类型 / 宏 / 常量声明，无函数原型）

### group_fnd_svc

**Foundation · 基础运行服务（timer/config/event）** · 可用条件：需启用子系统集 `runtime`

#### `foundation/include/fnd_config.h`

配置服务（04 §4.2.6）

```c
int fnd_config_default_u32(const char *key, uint32_t def)
```
- 说明：注册默认值（同一 key 重复注册返回 FND_E_STATE）

```c
int fnd_config_default_str(const char *key, const char *def)
```
- 说明：（头文件注释未写）

```c
int fnd_config_get_u32(const char *key, uint32_t *out, uint32_t def)
```
- 说明：读：key 不存在时写入并返回默认值

```c
int fnd_config_get_str(const char *key, char *buf, size_t len, const char *def)
```
- 说明：（头文件注释未写）

```c
int fnd_config_set_u32(const char *key, uint32_t v)
```
- 说明：写：返回 FND_OK / FND_E_NOMEM（表满）

```c
int fnd_config_set_str(const char *key, const char *v)
```
- 说明：（头文件注释未写）

```c
uint32_t fnd_config_count(void)
```
- 说明：已用 / 容量

```c
uint32_t fnd_config_capacity(void)
```
- 说明：（头文件注释未写）

```c
void fnd_config_reset(void)
```
- 说明：清空（仅单测用；不碰持久层）


#### `foundation/include/fnd_event.h`

事件总线（发布订阅）

```c
int fnd_event_subscribe(fnd_topic_t topic, fnd_event_handler_t h, void *arg)
```
- 说明：订阅；同一 (topic, handler, arg) 重复订阅返回 FND_E_STATE

```c
int fnd_event_unsubscribe(fnd_topic_t topic, fnd_event_handler_t h, void *arg)
```
- 说明：退订（Ability on_stop / on_destroy 必须调，否则重复订阅会累积）

```c
int fnd_event_publish(fnd_topic_t topic, const void *data, size_t len, uint8_t sync)
```
- 说明：发布；sync != 0 时在本线程内同步分发

```c
int fnd_event_publish_from_isr(fnd_topic_t topic, const void *data, size_t len)
```
- 说明：ISR 内发布：只入队，满则返回 FND_E_BUSY（不阻塞）

```c
int fnd_event_init(void)
```
- 说明：启动事件分发线程（首次发布时自动调用）

```c
uint32_t fnd_event_subscriber_count(void)
```
- 说明：（头文件注释未写）

```c
uint32_t fnd_event_pending(void)
```
- 说明：（头文件注释未写）

```c
void fnd_event_reset(void)
```
- 说明：清空订阅与队列（仅单测用）


#### `foundation/include/fnd_ext.h`

组件实现、服务层调用的扩展点（依赖倒置）

```c
uint32_t fnd_net_ip4(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
```
- 说明：构造网络序 IPv4 地址（纯函数，无状态）

```c
int fnd_net_backend_register(const fnd_net_backend_t *be)
```
- 说明：注册后端（只保留最近一次注册的那份）。
- @pre be 指向静态生命周期结构；成员至少填 socket/connect/send/recv/close · @post 后端可用，fnd_net_ready() 返回 1 · @isr 禁止

```c
void fnd_config_set_persist(fnd_config_persist_get_fn get, fnd_config_persist_set_fn set)
```
- 说明：注入/解除（NULL,NULL 解除）。传 NULL 后配置退化为纯内存表。 回调在**临界区之外**被调用：Flash 擦写是毫秒级，绝不能关中断去做。

```c
int fnd_config_has_persist(void)
```
- 说明：当前是否已接持久层（诊断/单测用）


#### `foundation/include/fnd_timer.h`

定时器（Foundation 对 OSAL 的薄封装）

```c
int fnd_timer_create(fnd_timer_t *out, const char *name, fnd_timer_fn fn, void *arg, uint64_t period_us, uint8_t auto_reload)
```
- 说明：创建定时器（静态分配）

```c
int fnd_timer_start(fnd_timer_t t, uint64_t first_delay_us)
```
- 说明：启动；first_delay_us = 0 表示立即按周期开始

```c
int fnd_timer_stop(fnd_timer_t t)
```
- 说明：停止（可再次 start）

```c
int fnd_timer_destroy(fnd_timer_t t)
```
- 说明：销毁并归还槽位（A3：Ability 反复启停必须用它，否则槽位耗尽）


#### `foundation/include/fnd_topics.h`

事件 topic 集中定义（架构 09 §3.2 的缺口）

- （本头仅类型 / 宏 / 常量声明，无函数原型）

### group_fnd_hw

**Foundation · 硬件服务（devmgr/devio/net/sensor）** · 可用条件：需启用子系统集 `hardware`

#### `foundation/include/fnd_devio.h`

面向角色的设备操作薄封装

```c
int fnd_led_on(fnd_dev_t dev)
```
- 说明：—— LED（HDF_IFACE_LED）——

```c
int fnd_led_off(fnd_dev_t dev)
```
- 说明：（头文件注释未写）

```c
int fnd_led_toggle(fnd_dev_t dev)
```
- 说明：（头文件注释未写）

```c
int fnd_led_is_on(fnd_dev_t dev, uint8_t *on)
```
- 说明：（头文件注释未写）

```c
int fnd_sensor_read(fnd_dev_t dev, float *temp_c, float *rh)
```
- 说明：—— 传感器（HDF_IFACE_SENSOR）——

```c
int fnd_gpio_write(fnd_dev_t dev, uint8_t level)
```
- 说明：—— GPIO（HDF_IFACE_GPIO）——

```c
int fnd_gpio_read(fnd_dev_t dev, uint8_t *level)
```
- 说明：（头文件注释未写）

```c
int fnd_gpio_toggle(fnd_dev_t dev)
```
- 说明：（头文件注释未写）


#### `foundation/include/fnd_devmgr.h`

设备管理器：按角色取设备（04 §4.2.3）

```c
fnd_dev_t fnd_devmgr_get_role(const char *role)
```
- 说明：按角色取设备句柄（+1 引用，用完 fnd_devmgr_put）

```c
const void *fnd_devmgr_get_ops(const char *role, const char *iface_type)
```
- 说明：按角色取接口指针；类型不符返回 NULL

```c
int fnd_devmgr_put(fnd_dev_t dev)
```
- 说明：归还引用

```c
int fnd_devmgr_has_role(const char *role)
```
- 说明：设备是否存在（用于降级判定，不产生引用）

```c
int fnd_devmgr_require(const char *role, fnd_dev_grade_t grade)
```
- 说明：按降级级别检查角色，把"缺设备"变成明确的返回值而不是分支散落各处

```c
uint32_t fnd_devmgr_cached(void)
```
- 说明：已缓存的角色数（容量 8）

```c
void fnd_devmgr_reset(void)
```
- 说明：清空缓存（仅单测用）


#### `foundation/include/fnd_net.h`

网络 socket 抽象（V0.2 / W3）

```c
int fnd_net_ready(void)
```
- 说明：是否已有后端可用

```c
int fnd_net_socket(int type)
```
- 说明：（头文件注释未写）

```c
int fnd_net_connect(fnd_sock_t s, uint32_t ip_be, uint16_t port, uint32_t timeout_ms)
```
- 说明：（头文件注释未写）

```c
int fnd_net_bind(fnd_sock_t s, uint32_t ip_be, uint16_t port)
```
- 说明：（头文件注释未写）

```c
int fnd_net_listen(fnd_sock_t s, int backlog)
```
- 说明：（头文件注释未写）

```c
fnd_sock_t fnd_net_accept(fnd_sock_t s, uint32_t timeout_ms)
```
- 说明：（头文件注释未写）

```c
int fnd_net_send(fnd_sock_t s, const void *buf, size_t len, uint32_t timeout_ms)
```
- 说明：（头文件注释未写）

```c
int fnd_net_recv(fnd_sock_t s, void *buf, size_t len, uint32_t timeout_ms)
```
- 说明：（头文件注释未写）

```c
int fnd_net_close(fnd_sock_t s)
```
- 说明：（头文件注释未写）


#### `foundation/include/sensor.h`

传感器子系统（hardware 集 / SAMGR SA_ID_SENSOR，V0.8 做实）

```c
int sensor_register(const char *name, const char *role, uint32_t period_ms, float delta, float lo, float hi)
```
- 说明：注册一个传感器（绑定设备角色；设备缺失返回 FND_E_NODEV，不拖垮启动）。
- @pre name/role 非 NULL；name 长度 < SENSOR_NAME_MAX；period_ms > 0 时 runtime 集需要已启用，否则只支持手动 sensor_refresh · @post 成功占用槽位并可选启动周期采样；重名返回 FND_E_STATE；表满返回 FND_E_NOMEM · @isr 禁止 上下文：任务上下文

```c
int sensor_refresh(const char *name)
```
- 说明：立即同步刷新一次（等价于一次周期采样）。
- @pre name 非 NULL · @post 读到新值并更新缓存/触发通知返回 FND_OK；未注册 NODEV；设备读失败 STATE · @isr 禁止 上下文：任务上下文

```c
int sensor_get(const char *name, float *v, uint32_t *age_ms)
```
- 说明：读最近缓存值与数据年龄。
- @pre name/v 非 NULL；age_ms 可为 NULL · @post 成功写入值与年龄（ms）并返回 FND_OK；尚无样本返回 FND_E_STATE；未注册 NODEV · @isr 禁止 上下文：任务上下文

```c
int sensor_subscribe(const char *name, sensor_cb_t cb, void *arg)
```
- 说明：订阅某个传感器的变化/阈值通知（每传感器一个回调，后订阅覆盖）。
- @pre name/cb 非 NULL · @post 成功保存回调并返回 FND_OK；未注册返回 FND_E_NODEV · @isr 禁止 上下文：任务上下文

```c
uint32_t sensor_dump(char *buf, size_t cap)
```
- 说明：诊断 dump：一行一个传感器。
- @pre buf 非 NULL 且 cap > 0 · @post 成功写入并返回字节数（不含 0）；cap 不足返回 0 不写半截 · @isr 禁止 上下文：任务上下文

```c
void sensor_reset(void)
```
- 说明：清空传感器表（仅单测用；停止并销毁定时器、归还设备引用）。
- @pre 无 · @post 传感器表为空 · @isr 禁止 上下文：任务上下文（单测）

```c
int sensor_register_svc(void)
```
- 说明：登记到 SAMGR（SA_ID_SENSOR / DEVICE 阶段）。
- @pre 无 · @post 已注册返回 FND_OK（重复调用返回 E_STATE） · @isr 禁止 上下文：任务上下文


### group_fnd_enh

**Foundation · 增强服务（gui/audio/dist）** · 可用条件：需启用子系统集 `enhanced`

#### `foundation/include/audio.h`

音频子系统（enhanced 集 / SAMGR SA_ID_AUDIO，V0.8 新增）

```c
int audio_out_open(uint32_t rate, uint8_t ch, uint8_t bits)
```
- 说明：打开输出流（取 audio.codec 设备并调 open(rate,ch,bits)）。
- @pre rate > 0；ch 为 1 或 2；bits 为 8 或 16 · @post 成功返回 FND_OK；无设备返回 FND_E_NODEV；参数错返回 FND_E_INVAL；已开流返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int audio_out_write(const uint8_t *pcm, size_t bytes)
```
- 说明：写一帧 PCM 数据（经环形缓冲转交 codec 的 write）。
- @pre 已开流；pcm 非 NULL；bytes > 0 且 <= AUDIO_RING_BYTES · @post 成功返回 FND_OK 并累计字节数；超缓冲返回 FND_E_NOMEM；未开流返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int audio_out_close(void)
```
- 说明：关闭输出流并归还设备引用。
- @pre 已开流 · @post 成功关闭返回 FND_OK；未开流返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int audio_set_volume(uint8_t pct)
```
- 说明：设置音量（0..100）。
- @pre 已开流；pct <= 100 · @post 成功返回 FND_OK；无设备返回 FND_E_NODEV；未开流返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int audio_in_start(audio_in_cb_t cb, void *arg)
```
- 说明：启动录音（可选；需 runtime 定时器）。
- @pre cb 非 NULL；设备角色 audio.codec 存在 · @post 成功返回 FND_OK；无设备返回 FND_E_NODEV；裁掉 hard/runtime 返回 FND_E_UNSUP · @isr 禁止 上下文：任务上下文

```c
int audio_in_stop(void)
```
- 说明：停止录音。
- @pre 无 · @post 停止成功返回 FND_OK；未启动返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
uint32_t audio_dump(char *buf, size_t cap)
```
- 说明：诊断 dump（状态 / 参数 / 累计字节数）。
- @pre buf 非 NULL 且 cap > 0 · @post 成功写入并返回字节数（不含 0）；cap 不足返回 0 不写半截 · @isr 禁止 上下文：任务上下文

```c
uint32_t audio_out_bytes(void)
```
- 说明：累计输出字节数（诊断/测试）。
- @pre 无 · @post 返回自本次开流以来成功 write 的总字节数 · @isr 允许（只读） 上下文：任意

```c
void audio_reset(void)
```
- 说明：复位全部状态并关闭流（单测用）。
- @pre 无 · @post 流关闭、计数清零、音量回到默认 80 · @isr 禁止 上下文：任务上下文（单测）

```c
int audio_register_svc(void)
```
- 说明：登记到 SAMGR（SA_ID_AUDIO / READY 阶段）。
- @pre 无 · @post 已注册返回 FND_OK · @isr 禁止 上下文：任务上下文


#### `foundation/include/dist.h`

分布式子系统（软总线 + KV 同步 + 跨节点触发）

```c
int dist_set_node_id(uint8_t id)
```
- 说明：设置本节点号（1..DIST_NODE_MAX-1）。默认 DIST_NODE_LOCAL(0)。 为什么需要它：帧头的 src_node 与 KV 的 LWW 裁决位都取这个值。之前写死 DIST_NODE_LOCAL，两个节点发出来的帧 src 全是 0 —— 收方既分不清谁改的，
- @pre id 在 1..DIST_NODE_MAX-1，且不得等于 DIST_BROADCAST · @isr 禁止（应在链路建立前调用一次）

```c
uint8_t dist_node_id(void)
```
- 说明：当前节点号（诊断）

```c
uint8_t dist_peer_id(uint8_t node_id, uint8_t peer_override)
```
- 说明：计算对端节点号（板级 EOS_DIST_PEER_ID 的纯函数形式，便于单测）。 peer_override != 0 → 显式指定（三节点以上拓扑必须这样给）； peer_override == 0 → 两节点默认推导：1 ↔ 2，其余节点默认对端 1。
- @pre node_id 在 1..DIST_NODE_MAX-1 · @post 返回 1..DIST_NODE_MAX-1；不修改任何内部状态 · @isr 允许（纯函数）

```c
int dist_set_link(dist_link_send_fn fn)
```
- 说明：注入链路。传 NULL 解除。
- @pre fn 静态生命周期；不得在中断里调用会阻塞的实现 · @post 跨节点能力可用；dist_link_ready() 返回 1 · @isr 禁止

```c
int dist_link_ready(void)
```
- 说明：是否已接入链路

```c
int dist_on_frame(const uint8_t *buf, uint16_t len)
```
- 说明：收帧入口：链路收到完整一帧后调用。 会做三件事：过滤目的地址 → 抬本地逻辑时钟 → 按类型更新 KV 或派发触发回调。 触发回调是**调用方注册的任意函数**，它可能发帧（例如"收到请求就回 ACK"），

```c
int dist_send(uint8_t dst_node, uint8_t type, const void *payload, uint16_t len)
```
- 说明：主动发一帧（底层用，一般由 kv_sync / sched_trigger 调）
- @isr 禁止

```c
int dist_serialize(const dist_frame_t *f, uint8_t *buf, uint16_t cap)
```
- 说明：把一帧序列化成字节（供链路实现复用）
- @post 返回写入的字节数；buf 不足返回负值 · @isr 允许

```c
int dist_deserialize(const uint8_t *buf, uint16_t len, dist_frame_t *out)
```
- 说明：从字节反序列化
- @post 返回 0 或负错误码 · @isr 允许

```c
int dist_register(void)
```
- 说明：注册进 SAMGR（SA_ID_DIST）。 为什么不自动注册：dist 属可裁集，裁掉 dist.c 时若还有代码引用它， 会变成链接错误。由应用在启用分布式时显式调一次，比条件编译干净。
- @post samgr_get(SA_ID_DIST) 返回 dist_ops_t* · @isr 禁止

```c
int dist_kv_set(const char *key, uint32_t value)
```
- 说明：LWW 的裁决规则（写清楚，免得两节点上各写各的理解）： 每条记录存 (值, 时间戳 seq, 写入者 node)； seq 是**写入者的 Lamport 逻辑时钟**，不是各自从 1 自增的计数器 ——
- @post 表满返回 FND_E_NOMEM（以前是静默丢弃） · @isr 禁止

```c
int dist_kv_get(const char *key, uint32_t *out)
```
- 说明：读本地。未设置返回 FND_E_NODEV（没有这个条目）。

```c
int dist_kv_sync(uint8_t dst_node)
```
- 说明：请求与某个节点同步（发送本机全部 KV，对方按 LWW 合并）

```c
uint32_t dist_kv_count(void)
```
- 说明：本地条目数（诊断）

```c
uint32_t dist_clock(void)
```
- 说明：当前 Lamport 逻辑时钟值（诊断 / 单测；下一次本地写入将拿到该值）

```c
void dist_clock_reset_ram(void)
```
- 说明：仅单测：把内存时钟复位为 1（不碰持久层），模拟重启后由持久层恢复。 下一次 tick/observe 会从 fnd_config("dist.clock") 重新载入。

```c
int dist_sched_register(uint16_t task_id, dist_trigger_fn fn)
```
- 说明：注册可被远端触发的任务（本机）
- @pre task_id 非 0；fn 非空 · @isr 禁止

```c
int dist_sched_trigger(uint8_t dst_node, uint16_t task_id, const void *arg, uint16_t len)
```
- 说明：触发远端节点上的任务
- @isr 禁止


#### `foundation/include/dist_link.h`

分布式链路的帧流层（把"帧"变成"字节流"，再把字节流还原成帧）

```c
void dist_link_set_out(dist_link_out_fn fn)
```
- 说明：注入底层出口。传 NULL 解除。

```c
int dist_link_out_ready(void)
```
- 说明：是否已注入出口（诊断）

```c
int dist_link_send(const uint8_t *buf, uint16_t len)
```
- 说明：作为 dist_set_link() 的回调：dist 给出序列化好的帧，这里加壳后交给出口。
- @pre buf 非空；len <= DIST_LINK_PAYLOAD_MAX · @post 已封包并交给出口（不保证对端收到）

```c
uint16_t dist_link_feed(const uint8_t *buf, uint16_t len)
```
- 说明：喂入收到的字节。内部状态机切出完整帧后立刻调 dist_on_frame()。
- @isr **默认禁止**。虽然本函数自身只做表更新与回调派发，但 dist_on_frame 的处理路径会走到"收到触发 → 回发帧"（dist_sched_trigger → 链路出口）， 而链路出口（USART 写、socket send）是阻塞的。若真的要在 ISR 里收帧， 必须保证没有任何已注册的触发回调会发帧 —— 这条约束没法在这里检查， 所以默认按禁止标注，需要 ISR 收帧时由集成方自行证明。

```c
void dist_link_tick(uint32_t now_ms)
```
- 说明：周期性维护（建议 1 ms 一次，与喂字节同一个循环里）。 时间由调用方给，不在这里调 osal_time —— 这样单测能用假时间精确复现 "半帧卡住 100 ms"这种场景，不必真的 sleep。

```c
int dist_link_up(uint32_t now_ms)
```
- 说明：链路是否"近期有过收帧"。超过 DIST_LINK_RX_TIMEOUT_MS 没收到就返回 0。 注意这是**单向**判据：只说明"对端有东西过来"，不说明"我们发得出去"。 两个方向都要判时，上层应同时看 tx 是否成功（dist_sched_trigger 的返回值）。

```c
uint32_t dist_link_partial_timeouts(void)
```
- 说明：半帧超时被强制复位的次数（诊断：持续增长说明波特率不匹配或对端在发垃圾）

```c
uint32_t dist_link_rx_frames(void)
```
- 说明：============================ 诊断 ============================

```c
uint32_t dist_link_rx_dropped(void)
```
- 说明：CRC 错 / 长度非法而丢弃的次数

```c
uint32_t dist_link_tx_frames(void)
```
- 说明：发出去了多少帧

```c
void dist_link_reset(void)
```
- 说明：清空接收状态机与计数（仅单测）

```c
int dist_link_pack(const uint8_t *payload, uint16_t len, uint8_t *buf, uint16_t cap)
```
- 说明：单帧封包（供单测与需要自己组包的地方复用）
- @post 返回写入字节数；cap 不足返回负错误码


#### `foundation/include/gui.h`

图形子系统（enhanced 集 / SAMGR SA_ID_GUI，V0.8 做实）

```c
int gui_init(uint16_t w, uint16_t h, uint8_t bpp)
```
- 说明：初始化（取 display.primary 设备并 init/开背光）。
- @pre w/h 在 1..GUI_MAX_W / 1..GUI_MAX_H；bpp == 1（单色）；底屏角色存在 · @post 成功返回 FND_OK；无显示设备返回 FND_E_NODEV；bpp 不支持返回 FND_E_UNSUP； 重复初始化返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int gui_deinit(void)
```
- 说明：反初始化（归还设备引用、复位状态）。
- @pre 无 · @post 未初始化也返回 FND_OK · @isr 禁止 上下文：任务上下文

```c
int gui_clear(uint16_t color)
```
- 说明：清屏（写帧缓冲并调 display fill）。
- @pre gui_init 已成功 · @post 返回 FND_OK；未初始化返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int gui_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
```
- 说明：矩形填充（坐标越界自动夹紧，不越写帧缓冲）。
- @pre gui_init 已成功；w/h 可为 0（无操作） · @post 返回 FND_OK；未初始化返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int gui_draw_text(uint16_t x, uint16_t y, const char *str, uint16_t color)
```
- 说明：绘制文本（5×7 内置字体；小写按大写渲染；越界部分裁剪）。
- @pre gui_init 已成功；str 非 NULL · @post 返回 FND_OK；未初始化返回 FND_E_STATE；str 空返回 FND_E_INVAL · @isr 禁止 上下文：任务上下文

```c
int gui_progress(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t pct)
```
- 说明：进度条（pct 0..100，超界夹紧；内部用矩形填充）。
- @pre gui_init 已成功；w >= 2、h >= 2 · @post 返回 FND_OK；未初始化返回 FND_E_STATE；尺寸非法返回 FND_E_INVAL · @isr 禁止 上下文：任务上下文

```c
int gui_flush(void)
```
- 说明：刷新：把帧缓冲经 display blit 输出（无脏区域时跳过）。
- @pre gui_init 已成功 · @post 返回 FND_OK；未初始化返回 FND_E_STATE · @isr 禁止 上下文：任务上下文

```c
int gui_register_svc(void)
```
- 说明：登记到 SAMGR（SA_ID_GUI / READY 阶段）。
- @pre 无 · @post 已注册返回 FND_OK · @isr 禁止 上下文：任务上下文


### group_framework

**业务框架层（ability/app/want/launcher/svc）** · 可用条件：需业务框架层（`app=demo`，`EOS_FRAMEWORK=1`）

#### `framework/include/ability.h`

能力单元（业务框架层权威入口）

- （本头仅类型 / 宏 / 常量声明，无函数原型）

#### `framework/include/app.h`

App / Context（re-export fnd_app + ctx 扩展）

```c
int fnd_app_ctx_subscribe(fnd_app_ctx_t *ctx, fnd_topic_t topic, fnd_event_handler_t h, void *arg)
```
- 说明：订阅事件并记录归属（归属某个 App 的 ctx）。
- @pre ctx/h 非 NULL；topic 非 FND_TOPIC_NONE；同一 App 订阅不超过 8 条 · @post 成功返回 FND_OK；同一 App 超过 8 条或全局池满返回 FND_E_NOMEM； 重复订阅返回 FND_E_STATE；App destroy 时自动退订 · @isr 禁止 上下文：任务上下文

```c
int fnd_app_ctx_unsubscribe(fnd_app_ctx_t *ctx, fnd_topic_t topic, fnd_event_handler_t h, void *arg)
```
- 说明：退订指定订阅（执行器仍会随 App destroy 自动退订剩余订阅）。
- @pre ctx/h 非 NULL · @post 找到归属记录并退订返回 FND_OK；未找到返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
int fnd_app_ctx_publish(fnd_app_ctx_t *ctx, fnd_topic_t topic, const void *data, size_t len)
```
- 说明：以 App 名义发布事件（异步广播）。
- @pre ctx 非 NULL；topic 非 FND_TOPIC_NONE；len <= FND_EVENT_MAX_DATA； len > 0 时 data 非 NULL · @post 已入事件队列返回 FND_OK；队列满返回 FND_E_BUSY · @isr 禁止 上下文：任务上下文

```c
int fnd_app_ctx_config_str(fnd_app_ctx_t *ctx, const char *key, char *out, size_t cap)
```
- 说明：读配置字符串（当前值；未设置时返回空串/已登记的默认值）。
- @pre ctx/key/out 非 NULL；cap > 0 · @post 成功写入以 0 结尾的配置值并返回 FND_OK；表满返回 FND_E_NOMEM · @isr 禁止 上下文：任务上下文

```c
uint32_t fnd_app_ctx_caps(fnd_app_ctx_t *ctx)
```
- 说明：取平台能力位（与 fnd_cap_mask 同值）。
- @pre ctx 非 NULL（为 NULL 返回 0） · @post 返回能力位掩码 · @isr 允许（只读） 上下文：任意


#### `framework/include/eos.h`

公共 API 单一聚合入口（版本/ABI 查询 + 常用公共头一次引入；V0.9 / V9-29）

```c
int eos_check_api(uint32_t expect_api)
```
- 说明：聚合入口 API/ABI 版本自检（应用入口可选调用一次；纯比较无副作用）。
- @pre expect_api 为调用方期望的 EOS_API_VERSION（通常直接传 EOS_API_VERSION 宏） · @post 相等返回 FND_OK(0)；不等返回 FND_E_INVAL(-200)；不改任何全局状态 · @isr 允许（纯比较，不阻塞、不分配） 上下文：任意


#### `framework/include/framework.h`

业务框架层聚合头 + C API 版本

```c
const char *framework_version(void)
```
- 说明：返回框架 API 版本字符串。
- @pre 无 · @post 返回静态字符串（不释放） · @isr 允许（只读常量） 上下文：任意

```c
uint32_t framework_dump(char *buf, size_t cap)
```
- 说明：聚合诊断：App 数 / Want 路由数 / 队列深度 / svc 缓存数 / Ability 数。
- @pre buf 非 NULL 且 cap > 0 · @post 成功写入以 0 结尾的一行文本并返回字节数（不含 0）；cap 不足返回 0 · @isr 禁止 上下文：任务上下文


#### `framework/include/launcher.h`

启动编排（按 priority 拉起 / 失败隔离 / DEGRADED / restart）

```c
int launcher_start_all(void)
```
- 说明：拉起全部已注册 App：按 priority 降序 create + start。
- @pre 已通过 fnd_app_register 登记 App · @post 单个失败不影响其余；requires 角色缺失标 DEGRADED； 打印一行 [app] 启动 n/m 失败 k 降级 d · @isr 禁止 上下文：任务上下文

```c
void launcher_stop_all(void)
```
- 说明：停止全部 App（按启动顺序的逆序），不销毁。
- @pre 无 · @post 已启动的 App 调 on_stop 并回到 STOPPED · @isr 禁止 上下文：任务上下文

```c
int launcher_restart(const char *app_name)
```
- 说明：重启单个 App（故障恢复 / 配置变更用）：stop → destroy → create → start。
- @pre app_name 非 NULL 且已登记 · @post 成功回到 RUNNING / DEGRADED；未登记返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
int launcher_app_state(const char *app_name, launcher_state_t *out)
```
- 说明：查询单个 App 状态。
- @pre app_name/out 非 NULL · @post 写入状态并返回 FND_OK；未登记返回 FND_E_NOOPS；参数空返回 FND_E_INVAL · @isr 禁止 上下文：任务上下文

```c
void launcher_stats(launcher_stats_t *out)
```
- 说明：统计：总数 / 已拉起 / 失败 / 降级。
- @pre out 非 NULL（为 NULL 时静默返回） · @post 写入统计 · @isr 禁止 上下文：任务上下文

```c
int launcher_dump(char *buf, size_t cap)
```
- 说明：诊断 dump（文本：首行 `boot_ms=<ms> apps=<n>`，随后一行一个 App：name STATE requires=x/y）。
- @pre buf 非 NULL 且 cap > 0 · @post 写入以 0 结尾的多行文本并返回字节数（不含 0）；cap 不足返回 0 不写半截 · @isr 禁止 上下文：任务上下文

```c
const char *launcher_state_name(launcher_state_t st)
```
- 说明：状态枚举转字符串（dump 与日志共用）。
- @pre 无 · @post 返回静态字符串，未知值返回 "?" · @isr 允许（只读常量） 上下文：任意


#### `framework/include/svc.h`

服务对接层（框架对下的唯一入口）

```c
int svc_get(samgr_id_t id, const char *iface, uint32_t need_caps, const void **out)
```
- 说明：按 ID 取服务接口（带缓存）。
- @pre id 非 0；iface 非 NULL；out 非 NULL · @post 成功写下接口指针并返回 FND_OK（命中缓存不重复查 SAMGR）； 未注册/未就绪返回 FND_E_NODEV；iface 不匹配返回 FND_E_NOOPS； caps 不足返回 FND_E_PERM；缓存满返回 FND_E_NOMEM · @isr 禁止（首次可能触发懒启动） 上下文：任务上下文

```c
int svc_get_by_name(const char *name, const char *iface, uint32_t need_caps, const void **out)
```
- 说明：按名字取服务接口（等价于先按名找 ID 再走 svc_get）。
- @pre name/iface/out 非 NULL · @post 成功写下接口指针并返回 FND_OK；找不到返回 FND_E_NODEV； iface/caps 错误语义同 svc_get · @isr 禁止 上下文：任务上下文

```c
int svc_put(samgr_id_t id)
```
- 说明：归还缓存项。
- @pre id 非 0 · @post 移除对应缓存项并返回 FND_OK；不在缓存返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
uint32_t svc_count(void)
```
- 说明：当前缓存项数量（诊断）。
- @pre 无 · @post 返回已缓存条目数 · @isr 允许（只读计数） 上下文：任意

```c
void svc_reset(void)
```
- 说明：清空缓存并重置订阅标记（仅单测用；samgr_reset 之后须调用）。
- @pre 无 · @post 缓存为空，下次调用重新订阅状态变化 · @isr 禁止 上下文：任务上下文（单测）


#### `framework/include/want.h`

意图（同步点名 / 异步队列）

```c
int want_register(const char *action, want_handler_t fn, void *ctx)
```
- 说明：注册一个 action 的处理者（action 保存指针，须为静态生命周期字符串）。
- @pre action/fn 非 NULL；action 长度 < FRAMEWORK_WANT_ACTION_MAX · @post 成功写入路由表；重复注册返回 FND_E_STATE；表满返回 FND_E_FULL · @isr 禁止 上下文：任务上下文；内部临界区极短，不可在 ISR 调用

```c
int want_unregister(const char *action, want_handler_t fn)
```
- 说明：注销路由（action 与 fn 必须同时匹配）。
- @pre action/fn 非 NULL · @post 匹配项被移除并返回 FND_OK；未找到返回 FND_E_NOOPS · @isr 禁止 上下文：任务上下文

```c
int want_send(const want_t *w)
```
- 说明：同步派发：调用 handler 并返回它的返回值。
- @pre w/w->action 非 NULL；param_len <= FRAMEWORK_WANT_PARAM_MAX； param_len > 0 时 w->param 非 NULL · @post 命中路由则返回 handler 的返回值；无路由返回 FND_E_NODEV； 参数非法返回 FND_E_INVAL；嵌套超过 2 层返回 FND_E_STATE · @isr 禁止（在调用方任务栈上执行 handler） 上下文：任务上下文；返回语义 = handler 返回值，调用方需判负值

```c
int want_post(const want_t *w)
```
- 说明：异步派发：参数与 action 拷入队列后立即返回，由框架工作线程调 handler。
- @pre w/w->action 非 NULL；param_len <= FRAMEWORK_WANT_PARAM_MAX； param_len > 0 时 w->param 非 NULL；首次调用须在任务上下文完成初始化 · @post 入队成功返回 FND_OK；无路由返回 FND_E_NODEV； 参数超限返回 FND_E_INVAL；队列满返回 FND_E_NOMEM（不阻塞） · @isr 允许（队列已初始化后走 ISR 安全带；未初始化时返回 FND_E_STATE） 上下文：任务或 ISR（handler 在框架工作线程执行）

```c
uint32_t want_count(void)
```
- 说明：路由表条数（诊断）。
- @pre 无 · @post 返回当前已注册路由数 · @isr 允许（只读计数） 上下文：任意

```c
uint32_t want_pending(void)
```
- 说明：异步队列待处理深度（诊断）。
- @pre 无 · @post 返回队列中尚未执行的工作项数（未初始化返回 0） · @isr 允许（只读计数） 上下文：任意

```c
void want_reset(void)
```
- 说明：清除全部路由并清空队列（仅单测用）。
- @pre 无（建议在无并发派发时调用） · @post 路由表为空、队列清空 · @isr 禁止 上下文：任务上下文（单测）


### group_comp_log

**组件 · log（分级日志）** · 可用条件：需启用组件 `log`

#### `components/utils/log/include/log.h`

日志组件

```c
int log_init(log_level_t min_level)
```
- 说明：初始化并启动后台输出线程

```c
int log_init_ex(log_level_t min_level, uint8_t start_thread)
```
- 说明：测试用：不启动后台线程，由调用方 log_flush() 驱动

```c
void log_set_level(log_level_t min_level)
```
- 说明：运行时调整级别（例如现场用命令打开 DEBUG）

```c
log_level_t log_get_level(void)
```
- 说明：（头文件注释未写）

```c
void log_set_sink(log_sink_fn fn)
```
- 说明：注入后端；NULL 表示丢弃（不崩，计数照常）

```c
void log_flush(void)
```
- 说明：把队列里现有的日志同步送出去（测试与关机前用）

```c
void log_get_stat(log_stat_t *out)
```
- 说明：统计快照

```c
void log_reset(void)
```
- 说明：清空队列与统计（仅单测用）

```c
void log_attach_hdf(void)
```
- 说明：接管 HDF 的日志输出（V0.4 W0）


### group_comp_kv

**组件 · kv（键值存储）** · 可用条件：需启用组件 `kv`

#### `components/storage/kv/include/kv.h`

键值存储（双页 A/B + CRC）

```c
int kv_init(void)
```
- 说明：挂载：选有效页并载入内存表；两页都无效时按"空配置"启动并返回 KV_E_CRC

```c
uint32_t kv_active_page(void)
```
- 说明：当前生效的页序号（诊断用；0/1 轮换）

```c
uint32_t kv_generation(void)
```
- 说明：当前代数（每次 commit +1）

```c
int kv_set_u32(const char *key, uint32_t v)
```
- 说明：（头文件注释未写）

```c
int kv_get_u32(const char *key, uint32_t *out)
```
- 说明：（头文件注释未写）

```c
int kv_set_str(const char *key, const char *v)
```
- 说明：（头文件注释未写）

```c
int kv_get_str(const char *key, char *buf, size_t len)
```
- 说明：（头文件注释未写）

```c
int kv_del(const char *key)
```
- 说明：（头文件注释未写）

```c
int kv_commit(void)
```
- 说明：把内存表落盘到"另一页"，成功后切换

```c
int kv_erase_all(void)
```
- 说明：清空（擦两页并清内存表），用于恢复出厂

```c
uint32_t kv_count(void)
```
- 说明：内存表里的条目数

```c
void kv_reset(void)
```
- 说明：仅单测用：清空内存状态，不碰 Flash

```c
int kv_bind_config(void)
```
- 说明：把 kv 挂成 fnd_config 的持久化后端（V0.1 T3）


### group_comp_fs

**组件 · fs（文件系统）** · 可用条件：需启用组件 `fs`

#### `components/storage/fs/include/fs.h`

轻量文件系统（POSIX 风格子集 + A/B 双页）

```c
int fs_init(void)
```
- 说明：挂载：选有效页（seq 更大且 CRC 通过）载入内存镜像

```c
int fs_format(void)
```
- 说明：擦除两页并建空文件系统（内存 + 落盘）

```c
int fs_open(const char *name, uint32_t flags)
```
- 说明：打开文件

```c
int fs_read(int fd, void *buf, size_t len, size_t *got)
```
- 说明：读；*got 返回实际字节数（到文件末尾时可能小于 len，且仍返回 FS_OK）

```c
int fs_write(int fd, const void *buf, size_t len)
```
- 说明：从当前位置写；超出当前大小会扩展（中间空洞填 0）

```c
int fs_seek(int fd, uint32_t off)
```
- 说明：定位到绝对偏移（允许 seek 到末尾，越界返回 FS_E_ARG）

```c
int fs_tell(int fd, uint32_t *off)
```
- 说明：当前偏移

```c
int fs_close(int fd)
```
- 说明：关闭句柄；不落盘（落盘由 fs_commit 决定）

```c
int fs_unlink(const char *name)
```
- 说明：删除文件；不落盘

```c
int fs_readdir(uint32_t idx, char *out_name, size_t cap, uint32_t *out_size)
```
- 说明：按序号枚举目录

```c
int fs_commit(void)
```
- 说明：把内存镜像提交到"另一页"，成功后切换

```c
uint32_t fs_active_page(void)
```
- 说明：当前生效页（0/1）与代数（每次 commit +1）

```c
uint32_t fs_generation(void)
```
- 说明：（头文件注释未写）

```c
uint32_t fs_used_bytes(void)
```
- 说明：已用字节（条目区）、文件数、空闲字节

```c
uint32_t fs_file_count(void)
```
- 说明：（头文件注释未写）

```c
uint32_t fs_free_bytes(void)
```
- 说明：（头文件注释未写）

```c
void fs_reset(void)
```
- 说明：仅单测：清内存状态，不碰 Flash


### group_comp_proto

**组件 · proto（协议帧）** · 可用条件：需启用组件 `proto`

#### `components/utils/proto/include/proto.h`

帧封装与校验（组件：proto）

```c
uint16_t proto_crc16_ccitt(const void *data, size_t len)
```
- 说明：CRC-16/CCITT-FALSE

```c
uint32_t proto_crc32(const void *data, size_t len)
```
- 说明：CRC-32/IEEE 802.3（反射，多项式 0xEDB88320）

```c
size_t proto_frame_encode(const proto_frame_t *f, uint8_t *out, size_t out_len)
```
- 说明：编码一帧

```c
int proto_frame_decode(const uint8_t *buf, size_t len, proto_frame_t *out, size_t *consumed)
```
- 说明：从字节流里解析一帧（支持粘包/拆包）

```c
int proto_init(void)
```
- 说明：服务登记（幂等）；纯函数组件本身无需状态初始化


### group_comp_ota

**组件 · ota（升级）** · 可用条件：需启用组件 `ota`

#### `components/update/ota/include/ota.h`

组件 ota（A/B 双槽 + 试运行 + 回滚）

```c
int ota_init(void)
```
- 说明：挂载：读两个槽头与元数据，确定活动槽

```c
int ota_begin(uint32_t version, uint32_t image_size)
```
- 说明：开始一次升级

```c
int ota_write(const void *buf, size_t len)
```
- 说明：顺序写入镜像；总长不得超过 begin 声明的 image_size

```c
int ota_finish(void)
```
- 说明：收尾：校验长度与 CRC，把槽头标为 PENDING，并登记"待试运行"

```c
int ota_confirm(void)
```
- 说明：试运行成功：PENDING → CONFIRMED，清除待试运行标记

```c
int ota_boot(void)
```
- 说明：启动判定（必须在 ota_init 之后调用一次）

```c
int ota_upgrade_from_source(ota_source_fn src, void *ctx, uint32_t version, uint32_t image_size)
```
- 说明：从包源整包升级（begin + 读源 + write + finish 的便捷封装）

```c
int ota_active_slot(void)
```
- 说明：（头文件注释未写）

```c
uint32_t ota_version(void)
```
- 说明：（头文件注释未写）

```c
uint32_t ota_image_size(void)
```
- 说明：（头文件注释未写）

```c
int ota_read(void *buf, size_t len, uint32_t off)
```
- 说明：读活动槽镜像（用于校验/差分升级）；off 越界返回 OTA_E_ARG

```c
void ota_reset(void)
```
- 说明：仅单测：清内存状态，不碰 Flash


### group_comp_net

**组件 · net（lwIP 适配）** · 可用条件：需启用组件 `net`

#### `components/communication/net/include/net.h`

网络组件（V0.2 / W3）

```c
int net_init(void)
```
- 说明：初始化协议栈并注册 fnd_net 后端

```c
int net_up(void)
```
- 说明：协议栈是否已就绪

```c
uint32_t net_loopback_ip(void)
```
- 说明：回环地址（网络序），测试与本地联调用

```c
int net_last_errno(void)
```
- 说明：最近一次 socket 操作失败时的底层 errno


## 2. 驱动子系统 API（设备驱动开发）

走同一条路：**自己的 `*_cfg_t` → 自己的 `*_ops_t` → `hdf_driver_entry_t`（bind / init / release）→ 在 bind 里按角色拿总线服务（`HDF_SERVICE_GET`）→ 调 `*_ops_t` 操作硬件**。

| 步 | 要做的事 | 看哪节 |
|---|---|---|
| 1 | 定配置结构体（如 `led_cfg_t { gpio_role; active_low; }`），与板 YAML `cfg:` 对应 | §2.1 |
| 2 | 写对外的 `*_ops_t`（如 `led_ops_t { on; off; toggle; is_on; }`） | §2.1 |
| 3 | 声明入口 `hdf_driver_entry_t { name; bind; init; release; }`，导出 `hdf_driver_<名>`；单测 / host 用 `hdf_driver_register(&entry)`，ARM 可用 `HDF_DRIVER_REGISTER(var, entry)` | §2.2 |
| 4 | `bind`：读 `dev->desc->config`；`hdf_device_get_role("led.run")` 取依赖设备；`HDF_SERVICE_GET(dev, HDF_IFACE_GPIO, HDF_ABI_GPIO, HDF_ABI_GPIO, gpio_ops_t)` 取总线 ops；挂 `dev->service_ops / service_type / service_abi` | §2.2 / §2.1 |
| 5 | `init`：探测 / 建链；时序用 `hdf_udelay`（<1 ms 忙等）/ `hdf_mdelay`（≥1 ms 可调度）；失败返回 `HDF_E_*` | §2.3 |
| 6 | `release`：`hdf_device_put` 归还依赖设备引用，清 `priv` | §2.2 |
| 7 | 上层取用：按角色拿设备 → `HDF_SERVICE_GET` 取 `*_ops_t`（NULL 必须判） | §2.1 |
| 8 | 可选：中断 `hdf_irq_register / unregister / enable / disable / clear`（ISR 内禁止阻塞） | §2.2 |
| 9 | 板上接通：板 YAML 加 `devices:` 项 → `python3 tools/gen_board.py --board <板>` 生成设备表 | `02-移植指南`（芯片移植层在源码仓） |

完整样板：`driver/peripheral/led.c`（LED 闪烁，不碰寄存器，只调 `gpio_ops_t`）与 `driver/peripheral/sensor/sht30.c`（I2C 器件，含 CRC 与转换等待）。

### 2.1 HDI 服务契约（`*_ops_t` / `*_cfg_t` / 宏）

每个外设类一组契约：`*_ops_t`（控制器 / 器件提供的能力）+ `*_cfg_t`（板 YAML 的 `cfg:` 段）+ 能力位宏。

#### `driver/hdi/include/adc_if.h`

ADC 服务契约（HDI）

**`adc_ops_t`**

```c
typedef struct {
    int (*read_raw)(hdf_device_t dev, uint8_t channel, uint16_t *raw);
    int (*read_mv)(hdf_device_t dev, uint8_t channel, uint32_t *mv);
    int (*config)(hdf_device_t dev, uint8_t channel, uint8_t resolution_bits);
} adc_ops_t;
```

**`hdf_adc_cfg_t`**

```c
typedef struct {
    uint8_t channel;
    uint8_t resolution;
    uint16_t vref_mv;
} hdf_adc_cfg_t;
```

- `channel`：默认通道
- `resolution`：有效位数，如 12
- `vref_mv`：参考电压（mV），0 = 驱动默认（3300）

宏：

- `HDF_ADC_CAP_CONT` = `(1u << 0)` —— 连续转换
- `HDF_ADC_CAP_DIFF` = `(1u << 1)` —— 差分输入
- `HDF_ADC_CAP_CALIB` = `(1u << 2)`

#### `driver/hdi/include/audio_if.h`

音频服务契约（HDI，器件类，V0.8 新增）

**`audio_ops_t`**

```c
typedef struct {
    int (*open)(hdf_device_t dev, uint32_t rate, uint8_t ch, uint8_t bits);
    int (*close)(hdf_device_t dev);
    int (*write)(hdf_device_t dev, const void *pcm, size_t bytes, uint32_t timeout_ms);
    int (*read)(hdf_device_t dev, void *pcm, size_t bytes, uint32_t timeout_ms);
    int (*set_param)(hdf_device_t dev, uint32_t rate, uint8_t ch, uint8_t bits);
    int (*volume)(hdf_device_t dev, uint8_t pct);
} audio_ops_t;
```

#### `driver/hdi/include/display_if.h`

显示服务契约（HDI，器件类）

**`display_ops_t`**

```c
typedef struct {
    int (*init)(hdf_device_t dev);
    int (*fill)(hdf_device_t dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
    int (*blit)(hdf_device_t dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const void *data);
    int (*backlight)(hdf_device_t dev, uint8_t level);
} display_ops_t;
```

#### `driver/hdi/include/flash_if.h`

Flash 分区访问契约（HDI）

**`flash_ops_t`** —— flash_ops_t —— 器件级契约（HDI）。 归类（W3 命名规则）：flash 与 gpio/led 同属**器件级**，ops 的第一个参数是 hdf_device_t 句柄，**不得**出现 hw 指针 —— hw 是总线级（i2c/spi/uart）才有

```c
typedef struct {
    int (*read)(hdf_device_t dev, uint32_t off, void *buf, size_t len);
    int (*write)(hdf_device_t dev, uint32_t off, const void *buf, size_t len);
    int (*erase)(hdf_device_t dev, uint32_t off, size_t len);
    uint32_t (*size)(hdf_device_t dev);
    uint32_t (*erase_size)(hdf_device_t dev);
} flash_ops_t;
```

宏：

- `HDF_FLASH_CAP_ERASE` = `(1u << 0)` —— 支持整扇区擦除

#### `driver/hdi/include/gpio_if.h`

GPIO 服务契约（HDI）

**`gpio_ops_t`**

```c
typedef struct {
    int (*config)(hdf_device_t dev, uint8_t mode, uint8_t pull);
    int (*write)(hdf_device_t dev, uint8_t level);
    int (*read)(hdf_device_t dev, uint8_t *level);
    int (*toggle)(hdf_device_t dev);
} gpio_ops_t;
```

**`hdf_gpio_cfg_t`** —— GPIO 引脚设备配置（对应 board yaml 的 cfg 段，由 gen_board.py 生成）

```c
typedef struct {
    uint16_t pin;
    uint8_t mode;
    uint8_t pull;
} hdf_gpio_cfg_t;
```

- `pin`：HDF_PIN('E', 0)
- `mode`：HDF_GPIO_IN / HDF_GPIO_OUT
- `pull`：HDF_GPIO_PULL_*

宏：

- `HDF_GPIO_CAP_IRQ` = `(1u << 0)` —— 支持中断上报
- `HDF_GPIO_CAP_PULL` = `(1u << 1)` —— 支持软件上下拉
- `HDF_GPIO_CAP_OPEN_DRAIN` = `(1u << 2)`

#### `driver/hdi/include/i2c_if.h`

I2C 服务契约（HDI）

**`i2c_ops_t`**

```c
typedef struct {
    int (*transfer)(hdf_device_t bus, uint16_t addr7, const uint8_t *tx, size_t txlen, uint8_t *rx, size_t rxlen, uint32_t timeout_us);
    int (*probe)(hdf_device_t bus, uint16_t addr7, uint32_t timeout_us);
} i2c_ops_t;
```

**`hdf_i2c_cfg_t`** —— I2C 控制器配置（board yaml 的 cfg 段）

```c
typedef struct {
    uint32_t speed_hz;
} hdf_i2c_cfg_t;
```

- `speed_hz`：100000 / 400000

宏：

- `HDF_I2C_CAP_10BIT` = `(1u << 0)` —— 10 位从地址
- `HDF_I2C_CAP_REPEATED` = `(1u << 1)` —— 写后读（repeated start）
- `HDF_I2C_CAP_PROBE` = `(1u << 2)` —— 支持纯地址探测
- `HDF_I2C_CAP_CLK_STRETCH` = `(1u << 3)`

#### `driver/hdi/include/led_if.h`

LED 服务契约（HDI，器件类）

**`led_ops_t`**

```c
typedef struct {
    int (*on)(hdf_device_t dev);
    int (*off)(hdf_device_t dev);
    int (*toggle)(hdf_device_t dev);
    int (*is_on)(hdf_device_t dev, uint8_t *on);
} led_ops_t;
```

**`led_cfg_t`** —— LED 驱动私有配置（对应 board yaml 的 cfg 段）

```c
typedef struct {
    const char *gpio_role;
    uint8_t active_low;
} led_cfg_t;
```

- `gpio_role`：依赖的 GPIO 设备角色，如 "led.run"
- `active_low`：1 = 低电平点亮

#### `driver/hdi/include/pwm_if.h`

PWM 服务契约（HDI）

**`pwm_ops_t`**

```c
typedef struct {
    int (*set)(hdf_device_t dev, uint32_t freq_hz, uint16_t duty_permille);
    int (*enable)(hdf_device_t dev, uint8_t en);
    int (*polarity)(hdf_device_t dev, uint8_t invert);
} pwm_ops_t;
```

- `polarity`：0=高有效 1=低有效

**`hdf_pwm_cfg_t`**

```c
typedef struct {
    uint8_t channel;
    uint32_t freq_hz;
    uint16_t duty_permille;
} hdf_pwm_cfg_t;
```

- `channel`：定时器通道
- `freq_hz`：初始频率，0 = 由驱动给默认值
- `duty_permille`：初始占空比 0..1000

宏：

- `HDF_PWM_CAP_INVERT` = `(1u << 0)` —— 可反相
- `HDF_PWM_CAP_CENTER` = `(1u << 1)` —— 中央对齐
- `HDF_PWM_CAP_BURST` = `(1u << 2)`

#### `driver/hdi/include/sensor_if.h`

传感器服务契约（HDI，器件类）

**`sensor_ops_t`**

```c
typedef struct {
    int (*read)(hdf_device_t dev, float *temp_c, float *rh);
    int (*read_raw)(hdf_device_t dev, int32_t *out, uint8_t *count);
    int (*self_test)(hdf_device_t dev);
} sensor_ops_t;
```

**`sht30_cfg_t`** —— SHT30 驱动私有配置（属器件，不属契约基类，但放同一头以免器件头满天飞）

```c
typedef struct {
    const char *bus_role;
    uint32_t sample_ms;
} sht30_cfg_t;
```

- `bus_role`：依赖的 I2C 设备角色，如 "i2c.main"
- `sample_ms`：建议采样周期，仅供上层调度参考

#### `driver/hdi/include/spi_if.h`

SPI 服务契约（HDI）

**`spi_ops_t`**

```c
typedef struct {
    int (*transfer)(hdf_device_t bus, const uint8_t *tx, uint8_t *rx, size_t len, uint32_t timeout_us);
    int (*cs)(hdf_device_t bus, uint8_t level);
} spi_ops_t;
```

**`hdf_spi_cfg_t`** —— SPI 控制器配置（board yaml 的 cfg 段）

```c
typedef struct {
    uint32_t speed_hz;
    uint8_t mode;
    uint8_t cs_pin;
} hdf_spi_cfg_t;
```

- `speed_hz`：0 = 默认 1 MHz
- `mode`：CPOL/CPHA 组合 0..3
- `cs_pin`：软件 CS 引脚；0xFF = 硬件自动 CS

宏：

- `HDF_SPI_CAP_CS_SW` = `(1u << 0)` —— 软件控制 CS
- `HDF_SPI_CAP_CS_HW` = `(1u << 1)` —— 硬件自动 CS
- `HDF_SPI_CAP_3WIRE` = `(1u << 2)` —— 半双工三线
- `HDF_SPI_CAP_LSB_FIRST` = `(1u << 3)`
- `HDF_SPI_CAP_LOOPBACK` = `(1u << 4)` —— 回环自测

#### `driver/hdi/include/uart_if.h`

UART 服务契约（HDI）

**`uart_ops_t`**

```c
typedef struct {
    int (*write)(hdf_device_t dev, const void *buf, size_t len, uint32_t timeout_us);
    int (*read)(hdf_device_t dev, void *buf, size_t len, uint32_t timeout_us, size_t *got);
    int (*config)(hdf_device_t dev, uint32_t baud, uint8_t databits, uint8_t parity, uint8_t stopbits);
} uart_ops_t;
```

**`hdf_uart_cfg_t`** —— UART 控制器配置（board yaml 的 cfg 段）

```c
typedef struct {
    uint32_t baud;
    uint8_t databits;
    uint8_t parity;
    uint8_t stopbits;
} hdf_uart_cfg_t;
```

- `baud`：0 = 默认 115200
- `databits`：5..8，0 = 默认 8
- `parity`：0=无 1=奇 2=偶
- `stopbits`：1 / 2，0 = 默认 1

宏：

- `HDF_UART_CAP_5BIT` = `(1u << 0)`
- `HDF_UART_CAP_6BIT` = `(1u << 1)`
- `HDF_UART_CAP_7BIT` = `(1u << 2)`
- `HDF_UART_CAP_8BIT` = `(1u << 3)`
- `HDF_UART_CAP_PARITY` = `(1u << 4)`
- `HDF_UART_CAP_2STOP` = `(1u << 5)`
- `HDF_UART_CAP_FLOW` = `(1u << 6)` —— 硬件流控
- `HDF_UART_CAP_RX_IRQ` = `(1u << 7)` —— 接收中断/回调

### 2.2 设备模型与驱动入口（`driver_framework.h`）

> 本文件对外只展开器件驱动用得到的部分：驱动入口、设备描述、设备对象字段、中断与延时。Host 注册（`hdf_host_register`）、设备表注册（`hdf_device_register`）、装配（`hdf_devmgr_init`）由板表生成器与启动流程调用，不属驱动作者接口。

**`hdf_device_desc_t`** —— 由 board/targets/ 下的 yaml 生成的静态表项

```c
typedef struct {
    const char *path;
    const char *driver;
    const char *bus;
    const char *role;
    uint16_t bus_addr;
    uint8_t init_level;
    uint8_t required;
    const void *config;
} hdf_device_desc_t;
```

- `path`："/dev/i2c0/sht30@0x44"
- `driver`：期望的驱动名，用于匹配
- `bus`：依附的总线设备名（不含 /dev/），如 "i2c0"；可为 NULL
- `role`：角色名，如 "sensor.temp_main"；可为 NULL
- `bus_addr`：i2c 从地址 / spi cs 号
- `init_level`：HDF_INIT_*
- `required`：1 = 失败则进安全模式
- `config`：驱动私有配置结构体指针

**`hdf_driver_entry_t`**

```c
typedef struct {
    const char *name;
    int (*bind)(hdf_device_t dev);
    int (*init)(hdf_device_t dev);
    void (*release)(hdf_device_t dev);
} hdf_driver_entry_t;
```

- `name`：与 desc->driver 匹配
- `bind`：解析配置、申请对象；不做 IO
- `init`：初始化硬件；可阻塞

**`hdf_device`** —— 设备对象（内部结构，驱动通过 API 访问字段）

```c
struct hdf_device {
    const hdf_device_desc_t *desc;
    const void *service_ops;
    const char *service_type;
    uint32_t service_abi;
    void *priv;
    uint32_t caps;
};
```

> 注册入口：host / 单测用 `hdf_driver_register(&entry)` 运行期登记（声明见 `driver_framework.h`）；ARM 静态段用宏 `HDF_DRIVER_REGISTER(var, entry)`。

**函数**

```c
int hdf_irq_register(uint16_t irq, uint8_t trigger, hdf_irq_handler_t h, void *arg)
```
- 说明：（头文件注释未写）

```c
int hdf_irq_unregister(uint16_t irq)
```
- 说明：（头文件注释未写）

```c
int hdf_irq_enable(uint16_t irq)
```
- 说明：（头文件注释未写）

```c
int hdf_irq_disable(uint16_t irq)
```
- 说明：（头文件注释未写）

```c
void hdf_irq_clear(uint16_t irq)
```
- 说明：（头文件注释未写）

```c
void hdf_udelay(uint32_t us)
```
- 说明：规则（违反会出偶发时序错，且极难查）： < 1 ms → hdf_udelay（忙等，基于架构周期计数器；禁止 > 1000 us） >= 1 ms → hdf_mdelay（内部走 drv_sleep_us，允许调度）

```c
void hdf_mdelay(uint32_t ms)
```
- 说明：允许调度

宏：

- `HDF_DRIVER_REGISTER(var, entry)` = `__attribute__((section(".hdf_drivers"), used)) static const hdf_driver_entry_t _hdf_drv_##var = (entry)`
- `HDF_IRQ_TRIG_RISING` = `0`
- `HDF_IRQ_TRIG_FALLING` = `1`
- `HDF_IRQ_TRIG_BOTH` = `2`
- `HDF_IRQ_TRIG_HIGH` = `3`
- `HDF_IRQ_TRIG_LOW` = `4`

### 2.3 取服务、延时、日志与句柄（`hdf_types.h` / `hdf_system_if.h`）

#### `driver/hdi/include/hdf_system_if.h`

驱动子系统的「装配期契约」

```c
hdf_device_t hdf_device_get_role(const char *role)
```
- 说明：按角色取设备句柄（推荐方式，角色在 board yaml 中定义）。
- @pre role 非空，且 yaml 里有对应角色 · @post 成功返回句柄并 +1 引用，用完必须 hdf_device_put； 失败返回 NULL（required=0 的设备缺失是正常情况） · @isr 禁止（涉及引用计数与临界区）

#### `driver/hdi/include/hdf_types.h`

驱动子系统的公共类型与约定（HDI 契约的基座）

```c
int hdf_device_put(hdf_device_t dev)
```
- 说明：归还引用（get/get_role/find_first 拿到时 +1）

```c
const void *hdf_service_check(hdf_device_t dev, const char *iface_type, uint32_t abi_min, uint32_t abi_max)
```
- 说明：类型安全的服务接口获取：校验 iface_type 与 abi 区间，失败返回 NULL 并打日志

宏：

- `HDF_OK` = `0`
- `HDF_E_INVAL` = `(-100)`
- `HDF_E_NODEV` = `(-101)` —— 设备不存在 / 未找到角色
- `HDF_E_NOOPS` = `(-102)` —— 服务接口缺失或类型不符
- `HDF_E_BUSY` = `(-103)` —— 总线被占用 / 队列满
- `HDF_E_TIMEOUT` = `(-104)`
- `HDF_E_IO` = `(-105)` —— 总线错误 / 器件无响应
- `HDF_E_NOMEM` = `(-106)`
- `HDF_E_UNSUP` = `(-107)` —— 该控制器/器件不支持此操作
- `HDF_E_STATE` = `(-108)` —— 状态错误（未初始化等）
- `HDF_E_ABI` = `(-109)` —— 接口版本不兼容
- `HDF_INIT_CLOCK` = `0` —— 时钟、电源、引脚复用
- `HDF_INIT_CONTROLLER` = `1` —— gpio / i2c / spi / uart / adc
- `HDF_INIT_STORAGE` = `2` —— flash / eeprom
- `HDF_INIT_DEVICE` = `3` —— sensor / display / phy
- `HDF_INIT_SERVICE` = `4` —— 网络接口、文件系统挂载
- `HDF_INIT_MAX` = `4`
- `HDF_PIN(port_char, pin_no)` = `((uint16_t)(((uint16_t)((port_char) - 'A') << 8) | ((pin_no) & 0xFF)))`
- `HDF_PIN_PORT(p)` = `((uint8_t)(((p) >> 8) & 0xFF))`
- `HDF_PIN_NUM(p)` = `((uint8_t)((p) & 0xFF))`
- `HDF_SERVICE_GET(dev, type, abi_min, abi_max, struct_type)` = `((const struct_type *)hdf_service_check((dev), (type), (abi_min), (abi_max)))`
- `HDF_LOG_TAG` = `"driver"`
- `HDF_LOG_E(fmt, ...)` = `hdf_log_emit(1, HDF_LOG_TAG, fmt, ##__VA_ARGS__)`
- `HDF_LOG_W(fmt, ...)` = `hdf_log_emit(2, HDF_LOG_TAG, fmt, ##__VA_ARGS__)`
- `HDF_LOG_I(fmt, ...)` = `hdf_log_emit(3, HDF_LOG_TAG, fmt, ##__VA_ARGS__)`

#### `driver/hdi/include/version.h`

HDI 接口版本（单一来源，对应 OH 的 drivers/interface/periph/v1_0）

宏：

- `HDF_HDI_VERSION_MAJOR` = `1u`
- `HDF_HDI_VERSION_MINOR` = `0u`
- `HDF_HDI_VERSION_PATCH` = `0u`
- `HDF_ABI_GPIO` = `1`
- `HDF_ABI_I2C` = `1`
- `HDF_ABI_SPI` = `1`
- `HDF_ABI_UART` = `1`
- `HDF_ABI_FLASH` = `1`
- `HDF_ABI_PWM` = `1`
- `HDF_ABI_ADC` = `1`
- `HDF_ABI_SENSOR` = `1`
- `HDF_ABI_LED` = `1`
- `HDF_ABI_DISPLAY` = `1`
- `HDF_ABI_AUDIO` = `1`
- `HDF_IFACE_GPIO` = `"gpio"`
- `HDF_IFACE_I2C` = `"i2c"`
- `HDF_IFACE_SPI` = `"spi"`
- `HDF_IFACE_UART` = `"uart"`
- `HDF_IFACE_FLASH` = `"flash"`
- `HDF_IFACE_PWM` = `"pwm"`
- `HDF_IFACE_ADC` = `"adc"`
- `HDF_IFACE_SENSOR` = `"sensor"`
- `HDF_IFACE_LED` = `"led"`
- `HDF_IFACE_DISPLAY` = `"display"`
- `HDF_IFACE_AUDIO` = `"audio"`

**`HDF_SERVICE_GET` 用法**：`HDF_SERVICE_GET(dev, HDF_IFACE_GPIO, HDF_ABI_GPIO, HDF_ABI_GPIO, gpio_ops_t)` —— 内部调 `hdf_service_check` 校验 `service_type` 与 ABI 区间，返回 `const struct_type *`；不匹配返回 NULL。

**引用计数约定**：`hdf_device_get_role` 返回的句柄带引用，用完必须 `hdf_device_put(dev)`；驱动 `release()` 里对 `bind()` 拿到的依赖设备各 put 一次。

**错误码**：成功 `HDF_OK`；失败返回负值 `HDF_E_*`（见 `hdf_types.h` 宏表）；不得自造错误码、不得返回裸 errno。

**时序**：`hdf_udelay(us)` 仅用于 `<1 ms` 且 `<=1000 us` 的忙等；`>=1 ms` 用 `hdf_mdelay(ms)`（可调度）。

---

> 生成器：`tools/gen_api_doc.py`（门禁 `--check` 在 `tools/check_all.sh` 第 1 步与 `verify_v09.sh` H 段）。
> 修改 API 注释 / 签名后请执行 `python3 tools/gen_api_doc.py --write` 并随提交更新本文件。
> 本文件只含对外两类接口；完整 75 头 / 429 函数（含内部层）见 `07-接口冻结清单.md`。
