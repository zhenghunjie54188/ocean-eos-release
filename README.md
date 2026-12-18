# OCEAN_eOS

**一个让开发者只写「驱动」和「业务逻辑」两件事的嵌入式 OS 框架。**

> 当前版本：**1.0.0**（单源：[VERSION](VERSION)）· 发布包形态：**芯片无关示例版**（PC 模拟跑通，不含芯片移植层）

## 1. 简介

MCU 开发里真正花时间的往往不是业务，而是 RTOS 适配、驱动分层、服务发现、裁剪与交付。
OCEAN_eOS 把这些做成框架底座，使用者只需要写两类代码：

| 你写什么 | 用哪类接口 | 入口 |
|---|---|---|
| **业务逻辑**（应用 / 组件） | 上层业务 API（Foundation 服务 + 业务框架 + 组件） | `#include "eos.h"` |
| **设备驱动**（器件驱动） | 驱动子系统 API（HDI 服务契约 `*_ops_t / *_cfg_t` + 驱动入口） | `#include "driver_framework.h"` |
| 其余 | 内核 KAL、总线控制器、服务发现、裁剪与发布体系、文档与门禁 | 框架提供 |

**V1.0 发布包只含一个示例驱动 + 一个示例 demo，不针对任何芯片**：
`driver/peripheral/led.c`（LED 闪烁示例，只依赖 `gpio_ops_t`）+ `apps/demo/`（业务示例），
在 PC 模拟平台（`driver/controller/host/` + `board/targets/host.yaml`）上直接构建运行。
框架本体**全量交付**，不裁任何子系统；各芯片（STM32F4 / ESP32-S3）移植层、板表与 ESP-IDF 工程
在源码仓库中提供，不在本发布包内。

## 2. 发布包内容

| 部分 | 内容 |
|---|---|
| 框架内核与驱动 | `kernel/`（KAL 5 能力域 + 支撑件）· `driver/` 框架 / HDI 契约 / PAL（全量子系统） |
| Foundation | samgr 服务总线 · ipc · task · err · cap · timer · config · event · devmgr · devio · net · sensor · gui · audio · dist |
| 业务框架层 | Ability / App / Want / Launcher / Ctx / Svc + 聚合入口 `eos.h` |
| 可裁剪组件 | log · kv · fs · proto · ota · net |
| 示例（各 1 个） | 示例驱动 `driver/peripheral/led.c` · 示例 demo `apps/demo/` · 示例板 `board/targets/host.yaml` |
| 模拟平台 | `driver/controller/host/`（GPIO/I2C/SPI/UART/PWM/ADC/Flash 的 PC 模拟） |
| 工具 | `tools/eos`（`trim / api / build / flash / accept`）+ `tools/gen_board.py` + `tools/eoslib` |
| 文档 | `docs/output/`（开发者指南 / 标准 / 用户手册 / 方案书）+ 根 `MANIFEST` + `.sha256` |

## 3. 快速开始

环境：Ubuntu 22.04+，`cmake ≥ 3.20`、`ninja`、`gcc`、`python3`。

```bash
tar -xzf ocean-eos-1.0.0.tar.gz && cd ocean-eos-1.0.0
sha256sum -c ocean-eos-1.0.0.tar.gz.sha256 2>/dev/null || true

./ocean-eos/tools/eos accept --check      # 核对 MANIFEST + 配置校验（config/project.yaml）
./ocean-eos/tools/eos build               # 生成声明 + 构建 build/native
./ocean-eos/tools/eos accept --native     # 跑自测
./ocean-eos/build/native/eos_app --ticks 10   # 看 demo 输出：demo done: ticks=10 heartbeats=10 led_toggles=10
```

- 查 API（按当前裁剪可用性）：`./ocean-eos/tools/eos api fnd_config`
- 裁剪（仅 Ubuntu 支持 TUI）：`./ocean-eos/tools/eos trim`
- 完整源码仓库另有：`./tools/eos build --target freertos|esp32`、`bash tools/verify_v09.sh` 等芯片移植与验收脚本。

## 4. 文档入口

| 你是 | 从这里开始 |
|---|---|
| 第一次看 | [docs/README.md](docs/README.md)（总导航 / 按读者路径 / 国标映射） |
| 发布包使用者 | [用户手册](docs/output/user/01-用户手册.md) |
| 写业务 / 写驱动 | [接口文档说明](docs/output/developer/01-接口文档说明.md) · **[API 参考](docs/output/developer/08-API参考.md)**（上层业务 API + 驱动子系统 API） |
| 裁剪 / 集成 | [裁剪手册](docs/output/developer/05-裁剪手册.md) · [组件开发指南](docs/output/developer/03-组件开发指南.md) |
| 移植到新芯片（源码仓） | [02-移植指南](docs/output/developer/02-移植指南.md)（ESP32-S3 专项指南在源码仓，不随本包） |
| 规范 / 合规 / 方案 | [发布清单与更新机制](docs/output/standards/08-发布清单与更新机制.md) · [接口冻结清单](docs/output/standards/07-接口冻结清单.md) · [第三方许可证](docs/output/standards/06-第三方许可证.md) · [方案书](docs/output/delivery/proposal/eos-方案书-v1.0.md) |

## 5. 发布与更新

- **版本单源**：[VERSION](VERSION)（`1.0.0`）；构建注入 `EOS_VERSION_STR`，启动打印 `[boot] 固件 Ocean_eOS V1.0.0（API 1）`。
- **发布包**（源码仓 `ocean-eos/` 目录内）：`bash tools/release.sh`（白名单入包 + `MANIFEST` + `.sha256`），
  `python3 tools/check_release.py --tar dist/ocean-eos-1.0.0.tar.gz [--build]` 校验；
  包内 `./ocean-eos/tools/eos accept --check` 核对清单。**本仓库不打标签、不推送、不对外分发**。
- **更新机制**：`tools/ota_tool.py`（清单 / 签名 / 防降级 / native 仿真）· 组件 `ota`（A/B 槽试运行回滚）；规范见
  [08-发布清单与更新机制](docs/output/standards/08-发布清单与更新机制.md)。
- 变更记录：[CHANGELOG.md](CHANGELOG.md) · 发布简介：[docs/releases/V1.0.0.0-发布简介.md](docs/releases/V1.0.0.0-发布简介.md)。

## 6. 边界

- 本发布包**不针对任何芯片**：不含 STM32F4 / ESP32-S3 控制器 LL、芯片板表、ESP-IDF 工程；PC 模拟平台用于验证逻辑与 API。
- 固件未随包分发：按需自行构建；ESP-IDF 工具链在源码仓库场景下使用。
- Windows 端裁剪 TUI 暂不支持（以 Ubuntu 为验收环境）。
- 整包不采集、不上传任何数据；许可与合规见下。

## 7. 许可证

- 项目代码：Apache-2.0（[LICENSE](LICENSE)）；第三方与版权声明见 [NOTICE](NOTICE)、[THIRD_PARTY.md](THIRD_PARTY.md)
- 完整口径：[06-第三方许可证](docs/output/standards/06-第三方许可证.md)
