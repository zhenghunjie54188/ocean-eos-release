# OCEAN_eOS 1.0.0 文档导航（发布包）

本目录是发布包随附的**对外文档**（规范 / 开发者指南 / 用户手册 / 方案书）。
完整文档体系（架构设计、立项与交付报告、过程报告）在源码仓库 `docs/` 中，不随发布包分发。

| 读者 | 从这里开始 |
|---|---|
| 使用者（拿板子/固件的人） | [output/user/01-用户手册.md](output/user/01-用户手册.md) |
| 二次开发者（裁剪 / 驱动 / 业务） | [output/developer/01-接口文档说明.md](output/developer/01-接口文档说明.md) · **[08-API参考.md](output/developer/08-API参考.md)** · [02-移植指南.md](output/developer/02-移植指南.md) · [05-裁剪手册.md](output/developer/05-裁剪手册.md) |
| 组件开发者 | [output/developer/03-组件开发指南.md](output/developer/03-组件开发指南.md) · [08-API参考.md](output/developer/08-API参考.md) |
| 调试 / 测试 | [output/developer/04-调试与测试指南.md](output/developer/04-调试与测试指南.md) · [06-性能基线.md](output/developer/06-性能基线.md) |
| 质量 / 评审 / 合规 | [output/standards/01-编码规范.md](output/standards/01-编码规范.md) · [05-Git提交规范.md](output/standards/05-Git提交规范.md) · [06-第三方许可证.md](output/standards/06-第三方许可证.md) · [07-接口冻结清单.md](output/standards/07-接口冻结清单.md) |
| 决策 / 方案 | [output/delivery/proposal/eos-方案书-v1.0.md](output/delivery/proposal/eos-方案书-v1.0.md) |

本包是**芯片无关的示例发布版**：框架全量（kernel / driver / foundation / framework / components 全子系统）+
一个示例驱动（`driver/peripheral/led.c`）+ 一个示例 demo（`apps/demo/`）+ PC 模拟平台（`driver/controller/host/`、
`board/targets/host.yaml`）。各芯片移植层、芯片板表与 ESP-IDF 工程在源码仓库中提供，不在本包内。

验收入口（在包根执行）：`./ocean-eos/tools/eos accept --check` → `./ocean-eos/tools/eos build`。
