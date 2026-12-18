# OCEAN_eOS

嵌入式小型操作系统框架：内核层由**内核子系统**（KAL + 并列 RTOS）与**驱动子系统**（HDI + 框架 + 适配 + 控制器）两个顶层子系统构成，一份驱动跑多个 RTOS。

> 定位见 [docs/proposals/V0.0.0.0-方案立项报告.md](../docs/proposals/V0.0.0.0-方案立项报告.md)：本阶段是**最小 MVP**，唯一目的是验证"五层分层是否成立"，不做产品。

## 完成判据（只有这一条）

同一份 `driver/` 与同一份 `apps/demo/`，**零修改**，在 `native` 与 `freertos` 两个 target 上编译通过、行为一致。

## 环境要求

| 项 | 版本 | 说明 |
|---|---|---|
| Ubuntu | 22.04 | 编译在虚拟机内进行 |
| gcc（native） | ≥ 11 | PC 上跑逻辑层与 mock 驱动 |
| arm-none-eabi-gcc | ≥ 10.3 | 交叉编译（S2 起需要） |
| CMake | ≥ 3.20 | 用 preset 驱动 |
| Ninja | ≥ 1.10 | 生成器 |
| Python | ≥ 3.8 | `tools/*.py`，仅用标准库 + pyyaml |

一键安装：

```bash
chmod +x tools/setup_ubuntu.sh && ./tools/setup_ubuntu.sh
# 重新登录，然后
source ~/.bashrc && check_env.sh
```

## 编译与测试

```bash
# 门禁（依赖规则 + 构建 + 单测，目标 < 30 秒）
bash tools/check_all.sh

# 分步
cmake --preset native
cmake --build build/native -j
ctest --test-dir build/native --output-on-failure
./build/native/tests/eos_test
```

`freertos` preset 从 **S2** 起可用（需要 `third_party/freertos/FreeRTOS-Kernel` 与 `cmake/toolchains/arm-none-eabi.cmake`）。

## 目录

```
kernel/                       【内核子系统】(subsystem: kernel)
├── kal/include/              KAL 契约：5 个能力域头，零 .c
├── rtos/{freertos,posix,zephyr}/kal/   每个 RTOS 一份实现
├── arch/{cortex-m4,m33,riscv,posix}/   指令架构（不是芯片）
├── ext/{diag,trace,cpup,backtrace}/    可裁扩展
├── utils/                    错误码 / 版本 / dump
└── support/{security,build-config}/    断言策略 / 栈保护 / 构建校验入口

driver/                       【驱动子系统】(subsystem: driver，7 个部件)
├── framework/core/{device,driver,host,manager,service,config}/
├── hdi/include/              服务契约 *_if.h + version.h（零 .c）
├── adapter/osal/             驱动侧 OSAL 双后端（原生 / KAL）+ irq/delay
├── adapter/platform/         六类控制器事务语义 + 总线对象池
├── controller/{stm32f4,host}/ 寄存器 / 内存寄存器模型
├── peripheral/               led / sht30 / host_flash
└── pal/include/driver_pal.h  6 组 *_ll_ops_t 契约

foundation/    L3 服务总线 / 事件 / 生命周期 / devmgr / config / ability
components/    L4 可裁剪能力包（communication/storage/utils/update，各自 bundle.json）
apps/          L5 Ability（只写业务）
board/         板级描述，YAML 是唯一事实来源；mcu/ 放芯片启动与链接脚本
config/ cmake/ 组件清单与构建脚本（产物在 build/）
tests/         osal_conformance / kernel / driver / hdf / fnd / 组件
tools/         门禁与生成器（resolve / gen_board / check_deps / check_kal_abi / baseline）
third_party/   submodule，只读
```

## 四条硬规则（违反即 CI 红）

| # | 规则 |
|---|---|
| R1 | `driver/` 不得 include 任何 RTOS 头；OS 能力只能经 `drv_osal.h`（唯一例外：`driver/adapter/osal/<后端>/`） |
| R2 | `components/` 不得 include 另一组件的头，也不得 include `driver/framework/core/` 内部头 |
| R3 | `apps/` 不得 include `driver/`、`kernel/`，不得出现 `#ifdef OS_*` |
| R4 | `kernel/**` 不得依赖 `driver/**`（`ext/` 也不例外）；RTOS 头只允许出现在 `kernel/rtos/` 与 `driver/adapter/osal/<后端>/` |
| R5 | 公开契约**只能加不能减**：删一个没人调用的声明，编译期不会报 —— 由 `tools/check_api_parity.py` 对 220 个历史符号逐个核 |

由 `tools/check_deps.py` 强制；KAL 契约漂移由 `check_kal_abi.py` 拦（契约 vs 实现），
契约静默丢失由 `check_api_parity.py` 拦（当前 vs 历史）。
**不要加白名单绕过**——绕一次这条规则就废了。

## 跑一遍 demo

```bash
cmake --preset native && cmake --build build/native -j
./build/native/eos_app --ticks 6
# 期望：4 个设备 probe ok，心跳 5 次，LED 翻转 5 次
```

`apps/demo` 里三个 Ability 覆盖了整条链路：定时器发事件 → 事件线程分发 →
Ability 按角色取设备 → 调 ops 操作引脚。应用层代码里没有 `hdf_`、没有 `osal_`、
没有 `#ifdef`。

## 当前进度

| 批 | 内容 | 状态 |
|---|---|---|
| S0a | 骨架、CMake、门禁、`osal.h` 落库 | ✅ |
| S0b | native port + OSAL 10 项一致性用例 | ✅ |
| S1a | HDF 核心（设备树/驱动/服务/注册表）+ gpio + host LL + led + `hdf_delay` | ✅ |
| S1b | Foundation 7 模块 + 7 项测试 | ✅ |
| S1c | `gen_board.py` + `board.yaml` + Ability（demo 纵切） | ✅ |
| S2a | FreeRTOS 配置 + 工具链 + `port/freertos`，交叉编译成 ARM 目标文件 | ✅ 待 VM 验证 |
| S2b | 启动文件 + 链接脚本 + `stm32f4_gpio_ll` + 时钟/串口 → 出 ELF、上板（**生死线**） | 🟡 代码就绪，待上板验证 |
| S2c | `i2c_ll` + `sht30` | ⛔ 等板子 |
| S3 | log/kv/proto + i2c/sht30 + `ability_sensor` + 选配/体积工具 | ✅ 代码完成（硬件未验） |
| V0.4.1 | HDF 三分（framework/soc/peripheral）+ PAL 公开头 | ✅ |
| **V0.5** | **内核层双子系统重构**：`kernel/`（kal+rtos+arch+ext+utils+support）+ `driver/`（7 部件）、HDI 拆分、驱动侧 OSAL 双后端 | ✅ 结构完成（构建与体积待 VM 验证，见交付报告） |

批次定义见 [立项报告 §7](../docs/proposals/V0.0.0.0-方案立项报告.md)。
