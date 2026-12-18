# lwIP 2.2.0（vendored）

| 项 | 内容 |
|---|---|
| 来源 | https://github.com/lwip-tcpip/lwip · tag `STABLE-2_2_0_RELEASE` |
| 许可 | BSD-3-Clause，见 `COPYING` |
| 引入方式 | **vendor**（不是 submodule），决策 D-V2-8 |
| 裁剪 | 删除 `src/apps/`（httpd/tftp/snmp/mqtt 等示例，本工程不用）与 `src/netif/ppp/` |

## 为什么 vendor 而不是 submodule

报告 Q-V2-3 原定 submodule（与 FreeRTOS 一致）。实际落地时发现：
开发机到 github 的 git 通道不可用（schannel 证书吊销检查失败、SSH 22 被拒），
只有 HTTP 可达。vendoring 让"git pull 即可构建"成立，不需要 `submodule update --init`。

代价（写清，别装作没有）：

- 仓库多约 2 MB 源码
- 升级要手工换目录 + 记录版本（本文件就是记录点）
- 与 `third_party/freertos`（submodule）方式不一致，属于已知的不统一

若将来 git 通道恢复，可转回 submodule，届时删除本目录并补 `.gitmodules` 条目。

## 使用约束

- **不要修改本目录下的任何文件**。需要改配置就写 `components/net/include/lwipopts.h`；
  需要改 arch 就写 `components/net/include/arch/cc.h`。
  直接改这里会让"升级 = 覆盖"这条路径失效。
- 只编译 `src/core`、`src/api`、`src/netif`（不含 `ppp/`），见 `CMakeLists.txt` 的 `LWIP_SOURCES`。
