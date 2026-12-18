# THIRD_PARTY —— 随仓库/发行包分发的第三方组件清单

> 本文件随源码与发布包分发；权威说明与义务见
> [docs/output/standards/06-第三方许可证.md](docs/output/standards/06-第三方许可证.md)。
> 本仓库自研代码许可：Apache-2.0（见 `LICENSE`）。

| 名称 | 版本 | 许可证 | 用途 | 来源 | 是否修改 | 许可文件（保留未删改） |
|---|---|---|---|---|---|---|
| FreeRTOS-Kernel | V11.3.0 | MIT | KAL 的 FreeRTOS 实现源码（ARM CM4F / posix Linux port） | https://github.com/FreeRTOS/FreeRTOS-Kernel | 否（上游源码未改；配置在 `kernel/rtos/freertos/FreeRTOSConfig.h`） | `ocean-eos/third_party/freertos/FreeRTOS-Kernel/LICENSE.md` |
| lwIP | 2.2.0 | BSD-3-Clause | `net` 组件的 TCP/IP 协议栈（vendor 方式） | https://savannah.nongnu.org/projects/lwip/ | 否（仅通过 `lwipopts.h` 配置与 `net` 适配层对接） | `ocean-eos/third_party/lwip/COPYING` |

## 不随本仓库/发布包分发的工具与 SDK

| 名称 | 许可证 | 说明 |
|---|---|---|
| ESP-IDF | Apache-2.0 | 由 `tools/setup_esp32.sh` 安装到 `$HOME/esp/esp-idf`，工程外部；用它构建的固件保留其 NOTICE |
| arm-none-eabi-gcc | GPL（带运行时例外） | 主机工具链，仅命令行调用；不作为库链接进自研产物 |
| Doxygen | GPL-2.0 | 仅文档构建工具，不参与固件构建与分发 |

## 许可边界速查

- 本仓库：**Apache-2.0**；可与其他许可（含 GPLv3）合并分发，**不得与 GPLv2-only 代码合并分发**。
- 不接受 GPL/AGPL 代码进入本仓库（`tools/check_license.py` 扫描：0 处）。
- 第三方原始 `LICENSE` / `COPYING` 文件保留且不修改。
