# OCEAN_eOS

**一个让开发者只写「驱动」和「业务逻辑」两件事的嵌入式 OS 框架。**

> 当前版本：**1.0.0** · 本仓库 = V1.0 发布包快照（芯片无关示例版）
> 本仓库 `main` 为发布快照（除本 README 增加下载/文档指引外，与 Release 附件 `ocean-eos-1.0.0.tar.gz` 内容一致：673 载荷 + MANIFEST = 674 文件）；
> 内部过程文档（立项 / 报告 / 架构过程稿）与芯片移植层不在本仓库公开。

## 1. 下载发布包（推荐）

- [ocean-eos-1.0.0.tar.gz](../../releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz)（约 1.3 MB）
- [ocean-eos-1.0.0.tar.gz.sha256](../../releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz.sha256)
- sha256：`49acc3332070f973b41a4dfb546f22d1ed94f2c1743a262120189b6a48c29b2b`

```bash
curl -fLO https://github.com/zhenghunjie54188/ocean-eos-release/releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz
curl -fLO https://github.com/zhenghunjie54188/ocean-eos-release/releases/download/v1.0.0/ocean-eos-1.0.0.tar.gz.sha256
sha256sum -c ocean-eos-1.0.0.tar.gz.sha256
tar -xzf ocean-eos-1.0.0.tar.gz && cd ocean-eos-1.0.0
```

本仓库 `Code → Download ZIP` 也是同一份发布快照（不含 MANIFEST 校验文件；需要完整校验请用上面的 Release 附件）。

## 2. 简介

MCU 开发里真正花时间的往往不是业务，而是 RTOS 适配、驱动分层、服务发现、裁剪与交付。
OCEAN_eOS 把这些做成框架底座，使用者只需要写两类代码：

| 你写什么 | 用哪类接口 | 入口 |
|---|---|---|
| **业务逻辑**（应用 / 组件） | 上层业务 API（Foundation 服务 + 业务框架 + 组件） | `#include "eos.h"` |
| **设备驱动**（器件驱动） | 驱动子系统 API（HDI 服务契约 `*_ops_t / *_cfg_t` + 驱动入口） | `#include "driver_framework.h"` |
| 其余 | 内核 KAL、总线控制器、服务发现、裁剪与发布体系 | 框架提供 |

**V1.0 发布包只含一个示例驱动 + 一个示例 demo，不针对任何芯片**：
`driver/peripheral/led.c`（LED 闪烁示例，只依赖 `gpio_ops_t`）+ `apps/demo/`（业务示例），
在 PC 模拟平台（`driver/controller/host/` + `board/targets/host.yaml`）上直接构建运行。
框架本体**全量交付**，不裁任何子系统；各芯片移植层、板表与 ESP-IDF 工程不在本发布包内。

## 3. 快速开始（PC 模拟，不用板子）

环境：Ubuntu 22.04+，`cmake ≥ 3.20`、`ninja`、`gcc`、`python3`。

```bash
./ocean-eos/tools/eos accept --check      # 核对 MANIFEST + 配置校验
./ocean-eos/tools/eos build               # 生成声明 + 构建 build/native
./ocean-eos/tools/eos accept --native     # 跑 46 项自测（ctest）
./ocean-eos/build/native/eos_app --ticks 10   # demo done: ticks=10 heartbeats=10 led_toggles=10
```

- 裁剪（仅 Ubuntu 支持 TUI）：`./ocean-eos/tools/eos trim`（配置在 `config/project.yaml`）
- 查 API（按当前裁剪可用性）：`./ocean-eos/tools/eos api fnd_config`
- 示例 API 参考：`docs/output/developer/08-API参考.md`（上层业务 API + 驱动子系统 API）

## 4. 文档入口（均在仓库内）

| 你是 | 从这里开始 |
|---|---|
| 第一次看 | [docs/README.md](docs/README.md)（总导航 / 按读者路径 / 国标映射） |
| 发布包使用者 | [docs/output/user/01-用户手册.md](docs/output/user/01-用户手册.md) |
| 写业务 / 写驱动 | [docs/output/developer/01-接口文档说明.md](docs/output/developer/01-接口文档说明.md) · [08-API参考.md](docs/output/developer/08-API参考.md) |
| 裁剪 / 集成 | [docs/output/developer/05-裁剪手册.md](docs/output/developer/05-裁剪手册.md) · [03-组件开发指南.md](docs/output/developer/03-组件开发指南.md) |
| 移植到新芯片 | [docs/output/developer/02-移植指南.md](docs/output/developer/02-移植指南.md)（芯片移植层需从项目维护方获取） |
| 规范 / 合规 / 方案 | [docs/output/standards/08-发布清单与更新机制.md](docs/output/standards/08-发布清单与更新机制.md) · [07-接口冻结清单.md](docs/output/standards/07-接口冻结清单.md) · [06-第三方许可证.md](docs/output/standards/06-第三方许可证.md) · [docs/output/delivery/proposal/eos-方案书-v1.0.md](docs/output/delivery/proposal/eos-方案书-v1.0.md) |

## 5. 版本与更新

- 版本单源：`VERSION`（`1.0.0`）；启动打印 `[boot] 固件 Ocean_eOS V1.0.0（API 1）`。
- 更新机制：`tools/ota_tool.py`（清单 / 签名 / 防降级 / native 仿真）· 组件 `ota`（A/B 槽试运行回滚）；规范见 `docs/output/standards/08-发布清单与更新机制.md`。
- 变更记录：[CHANGELOG.md](CHANGELOG.md) · 本版说明见 [V1.0.0 Release](../../releases/tag/v1.0.0)（下载与校验用附件 Assets）
- 后续版本在同一仓库 Releases 发布；源码树更新即新的发布快照提交。

## 6. 边界

- 本发布包**不针对任何芯片**：不含 STM32F4 / ESP32-S3 控制器 LL、芯片板表、ESP-IDF 工程，也不含内部过程文档；PC 模拟平台用于验证逻辑与 API。
- 固件未随包分发：按需自行构建。
- Windows 端裁剪 TUI 暂不支持（以 Ubuntu 为验收环境）。
- 整包不采集、不上传任何数据。

## 7. 许可证

项目代码：Apache-2.0（[LICENSE](LICENSE)）；第三方与版权声明见 [NOTICE](NOTICE)、[THIRD_PARTY.md](THIRD_PARTY.md)
完整口径：[docs/output/standards/06-第三方许可证.md](docs/output/standards/06-第三方许可证.md)

## 8.联系方式

邮箱：2304824113@qq.com
欢迎各位提出宝贵意见！
