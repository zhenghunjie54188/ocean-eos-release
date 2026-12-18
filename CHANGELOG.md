# 更新日志（CHANGELOG）

本文件记录 OCEAN_eOS 面向使用者的重要变更。格式参考 Keep a Changelog，
版本号遵循语义化版本、单源为仓库根 `VERSION`；详细验收见 `docs/releases/`。

## [1.0.0] — 2026-12-18

### 发布
- **release**：V1.0 正式发布包改为**芯片无关示例版**——框架全量交付（不裁任何子系统）+ 一个示例驱动 `driver/peripheral/led.c` + 一个示例 demo `apps/demo/` + PC 模拟平台 `driver/controller/host/`；发布包排除芯片移植层实现（`controller/{esp32s3,stm32f4}/*.c`，保留其 `bundle.json` 部件声明；`board/mcu/*`）、`esp32/` 工程、非 host 板表、芯片脚本、`apps/min`、`sht30` 示例与其测试、`07-ESP32-S3移植指南`（均保留在源码仓）
- **version**：版本单源 `0.9.0 → 1.0.0`（`VERSION` / CMake / 启动 banner / `eos --version` / 工具与文档口径同步）
- **readme**：根 `README.md` 重写为 V1.0 简介（只写驱动 + 业务逻辑两类接口、发布包内容、快速开始、边界）
- **releases**：新增 `docs/releases/V1.0.0.0-发布简介.md` 并登记版本索引；用户手册/标准文档同步 V1.0 口径

### 文档
- **api-doc**：API 参考收窄为对外两类接口（上层业务 + 驱动子系统，53 头/283 函数/12 组/22 契约结构体）；新增 HDI 契约结构体与宏渲染；内部层不收录

## [0.9.0] — 2026-12-18（开发批次台账）

### 新增
- **trim**：三脚本库化+config/project.yaml+TUI四页+eos统一入口（`1c6e9ca`）
- **api**：全公共头 @ingroup 归属门禁 + 裁剪闭包驱动 API 索引（`5abfd83`）
- **license**：NOTICE/THIRD_PARTY/06-第三方许可证 + check_license 门禁 + 合规声明（`285d3f8`）
- **esp32**：0.1 批——I2C/PWM LL + 常驻 demo + Xtensa 回溯 + 板级设备（`f76eefd`）
- **tui**：验收反馈增强——rtos 可选、子系统集→成员两级裁剪、内核配套组件说明、界面重排（`c26ba48`）
- **d7**：0.2 批——六组件迁 SAMGR AUTO 编排 + 启动序回归用例 + L-4 性能基线工具（`b80a66a`）
- **rel**：0.7+0.9 批——版本单源/提交规范/发布包 + 接口冻结基线与 eos.h 聚合入口（`20e760c`）
- **security**：0.5 批——静态安全门禁 + 解析器逆向用例 + 威胁模型与安全评估（`61e6771`）
- **ota**：0.8 批——更新清单/签名/防降级/回滚仿真 + ESP32 OTA 分区参考（`9c44a20`）
- **test**：0.10 批——覆盖率门禁 + 板上测试运行器 + 测试三件套与质量评估报告（`ac6485d`）
- **three-props**：0.3+0.4 批——编译期可配/内核配套件裁剪/launcher 启动耗时 + 三性表 + 实测回填（`70f1bee`）
- **api-doc**：新增离线《API 参考》自动生成（75 头/429 函数/26 组）并随发布包分发（`596f0e5`）

### 修复
- **review**：高级代码检测工程师评审修复（`955cd44`）
- **v09**：修 doxygen 告警（version.h @brief 的 <periph> 模板标签）+ verify 脚本 #ifdef 断言（`a99887a`）
- **d7**：六组件直调 init 恢复 register_ready 语义（修 comp_svc_test）+ 出包子 shell + perf 路径（`95cd3e2`）
- **esp32**：main 组件显式 REQUIRES app_update（eos_ota_esp32.c 用 esp_ota_ops.h）（`528113e`）
- **esp32**：实机首测三项修复——Xtensa 回溯深度/PWM init 回读/板上 task_dump + OTA factory 判定（`cae8527`）

### 文档
- **v09**：0.6 批——README/文档导航重写 + 国标映射 + 用户手册/方案书 + check_docs 三项新门禁（`bc0d73b`）
- **changelog**：刷新 CHANGELOG（含 0.5–0.10 / 0.6 批次提交）（`214a097`）
- **changelog**：刷新 CHANGELOG（含 0.3/0.4 三性批与 0.7/0.9/0.5/0.8/0.10 修复）（`878f1c6`）
- **v09**：上板复测通过——台账/基线/指南回填 ESP32-S3 实测（V9-1/2/3/26 PASS）（`3214020`）
- **changelog**：刷新 CHANGELOG（含上板复测与文档回填）（`e7cbbfd`）
- **v09**：L-5 蓝灯 GPIO2 确认 + OTA 用途/边界决策 + 0.11 就绪评审记录（`1ee3646`）
- **changelog**：刷新 CHANGELOG（L-5 确认 + OTA 决策 + 0.11 就绪评审）（`711411c`）
- **v09**：收口报告占位 + 新增发布内容预览（发布前确认用）（`b4e9fef`）
- **changelog**：刷新 CHANGELOG（报告收口 + 发布内容预览）（`db6fffc`）
- **changelog**：刷新 CHANGELOG（API 参考文档 + 门禁）（`47e8604`）
- **api**：API 参考增补分层读者指引（R3：app 只用 eos.h/框架/Foundation/组件；kernel/driver 属移植与驱动开发）（`84cabf1`）

### 构建与工具
- **tools**：perf_baseline.sh 补可执行位（check_all 1e 要求）（`e7216d5`）

> 生成方式：`python3 tools/gen_changelog.py --write`（由基线之后的提交生成，人工审校后提交）。
