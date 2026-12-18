# OCEAN_eOS 方案书 v1.0

> **文档信息**
> - 类型：方案书（对外交付件）
> - 状态：现行
> - 适用版本：V0.9+
> - 最后核对：2026-12-18

## 1. 定位（一句话）

面向 MCU 的**分层、可裁剪、契约先行**的嵌入式 OS 框架：KAL 统一多种 RTOS，HDF 统一外设驱动，
Foundation 提供服务的显式编排，业务框架层提供 Ability/Want 模型；裁剪与 API 可经 TUI 与索引可视化，
发布与更新走清单/签名/回滚闭环。

## 2. 技术架构（六层，契约不变）

| 层 | 职责 | 对外契约 |
|---|---|---|
| 内核（KAL / RTOS / arch / 支撑件） | 线程/同步/时间/临界区 5 能力域；posix / FreeRTOS / ESP-IDF / Zephyr 端口；diag/trace/cpup/backtrace | 见 [07-接口冻结清单](../../standards/07-接口冻结清单.md) 的 `group_osal`/`group_kernel` |
| 驱动（HDF / PAL / 驱动框架 / 控制器） | HDI 外设服务契约（GPIO/I2C/SPI/UART/PWM/ADC/Flash/Sensor/LED/Display/Audio）；YAML 设备表 → C；MCU LL | `group_hdf_*` / `group_driver_fw`；移植见 [02-移植指南](../../developer/02-移植指南.md) |
| Foundation（基础服务） | samgr 服务总线（SERVICE/DEVICE/READY 阶段 + AUTO 编排）、ipc、task、event、config、timer、devmgr、devio、dist、sensor、gui、audio | [01-接口文档说明](../../developer/01-接口文档说明.md) |
| 业务框架层 | Ability（能力生命周期）、App（应用模型）、Want（同步点名 + 异步队列）、Launcher、Ctx、Svc + 聚合入口 `eos.h` | `group_framework` |
| 可裁剪组件 | log、kv（双页 A/B 抗断电）、fs、proto（帧+CRC）、ota（A/B 槽试运行回滚）、net（lwIP 适配） | 各组件头（`group_comp_*`） |
| 应用 | demo（样板：Ability + 业务框架层 + 常驻/冒烟两种模式）、min | — |

**裁剪模型**：单一配置载体 `config/project.yaml`（target/board/rtos/subsystems/members/components/app）；
四页 TUI（`eos trim`）可视化校验并生成声明；`eos api` 按裁剪闭包给出可用 API（未启用显示代价）。
详见 [05-裁剪手册](../../developer/05-裁剪手册.md)。

## 3. 关键指标（有据可查；未实测标注来源）

| 指标 | 当前值 / 证据 | 状态 |
|---|---|---|
| ARM 全量体积（STM32F407，freertos 全量档） | V0.8 基线 FLASH 63856 B（48.7%）/ RAM 63452 B（64.5%）；门禁 ≤128 KB FLASH / ≤96 KB RAM 软上限 | V0.8 已验；V0.9 `check_all` 第 8 步通过（2026-12-18） |
| 用例规模 | V0.8 基线 native 44/44 · ASan 44/44 · min 39/39；V0.9 新增 `parser_fuzz_test`、`ota_manifest_test` 等 | V0.8 已验；V0.9 待 VM 回传 |
| 上下文切换 / tick 抖动 / 启动耗时 | `tests/perf/test_perf.c` + `perf_baseline.sh`，测法与表格见 [06-性能基线](../../developer/06-性能基线.md) | 已实测回填（native + ESP32，见 06 §3；Boot t_ms=14 / 85 ms） |
| 接口冻结 | 75 公共头 / 429 函数声明基线（`api_frozen.txt`），只增不改门禁 | 已落盘 |
| 静态安全 | 危险 API / 格式串 / 密钥 / 缓冲契约 / 临界区五规则，当前 0 命中 0 豁免 | 已落盘（自检通过） |
| 解析器健壮性 | proto/dist/want/kv/config/log 六面随机+边界用例（固定种子） | 已落盘（待 VM 跑 ctest） |
| 更新安全 | 清单结构/镜像 sha256/HMAC-SHA256 签名/硬件绑定/防降级/同级/下限；未确认重启回滚 | native 24 检通过；ESP32 参考实现已上板编译运行（factory `ota.confirm=0`），完整更新/回滚流程待推送通道 |
| 开源合规 | Apache-2.0；第三方 FreeRTOS 11.3(MIT) / lwIP 2.2.0(BSD-3)；GPL/AGPL 0 引入 | 已验 |
| 发布包 | 白名单 + MANIFEST + sha256；`check_release` 六项 + 独立解包构建 | 工具在；待 VM `--build` |

> 所有指标都可用仓库内命令复现；口径与复现命令见对应文档，不引用未落盘的「口头数字」。

## 4. 工程与质量体系

- **8 步门禁** `check_all.sh`：静态契约（分层/API/注解/C99/临界区/安全/合规/提交规范/冻结基线）→ 选配校验 → native 构建 → ctest → ASan/UBSan → Doxygen 0 warning → min 裁剪档 → ARM 体积门禁；
- **判据脚本** `verify_v09.sh`：A–L 段逐项 `PASS/FAIL`，与立项判据 V9-1…V9-43 一一对应；
- **提交与发布**：三线分支（main / dev / release）、`type(scope): subject` 门禁、`VERSION` 单源、发布包与清单、[05-Git提交规范](../../standards/05-Git提交规范.md)；
- **更新机制**：[08-发布清单与更新机制](../../standards/08-发布清单与更新机制.md)；
- **安全自评**与 **SQuaRE 质量自评**：见源码仓库 `docs/output/reports/analysis/`（过程报告不随发布包分发）。

## 5. 差异化

| 关注点 | 本方案做法 vs 常见做法 |
|---|---|
| 换 MCU / 换 RTOS | KAL + HDF 双抽象 + 契约门禁（`check_deps`/`check_hdi`/`check_api`）；移植按指南做减法 |
| 裁剪 | 组件 × 子系统集 × 集内成员三级；单一 `project.yaml`；TUI 实时闭包与冲突；裁剪后 API 索引可见 |
| 启动顺序 | 显式生命周期登记（EARLY→SERVICE→DEVICE→ABILITY→READY）+ samgr 阶段编排，不靠隐式构造 |
| 可靠性 | 静态内存为主（禁堆分配门禁）、kv 双页 A/B、ota A/B 槽试运行回滚、栈水位诊断 |
| 质量证据 | 判据 ↔ 用例 ↔ 门禁一一可追溯；未测/待硬件逐条标注，不冒充 |

## 6. 路线（V0.9 → V1.0）

| 阶段 | 内容 | 状态 |
|---|---|---|
| V0.9 | 发布准备与标准化：遗留收口（ESP32 I2C/PWM/常驻/回溯）、三性改进、文档国标对齐、提交/发布体系、安全门禁与解析器用例、API 冻结与 `eos.h`、更新机制、裁剪 TUI 与 API 索引、开源合规 | 开发/验收中（暂不发布） |
| V1.0 | 就绪评审：全量门禁 + 干净发布包复验 + 使用者验收（`eos accept`）；`release/v1.0` + 标签（收到发布指令后） | 待 |
| V1.0 后 | 帧签名/鉴权、TLS、Secure Boot（STM32 bootloader）、ECDSA 签名、Zephyr ARM 体积、RT-Thread 端口等另立项 | 登记 |

## 7. 交付物清单

- 源码/发布包（`tools/release.sh` 产出 `ocean-eos-<ver>.tar.gz` + `.sha256` + 包内 `MANIFEST`）；
- 对外文档：用户手册、开发者指南 01–07、规范 01–08、本方案书；
- 工具：`tools/eos`、门禁套件（`check_all.sh` 等）、`ota_tool.py`、`coverage.py`、`perf_baseline.sh`；
- 测试：`tests/**`（单元/集成/组件/框架/性能/安全/更新）；
- 许可与合规：`LICENSE`（Apache-2.0）、`NOTICE`、`THIRD_PARTY.md`。

## 8. 许可

Apache-2.0。第三方声明见 `THIRD_PARTY.md` / [06-第三方许可证](../../standards/06-第三方许可证.md)。
商标（STM32 / ESP32 / ESP-IDF / FreeRTOS / lwIP）仅作事实引用，不暗示背书。
