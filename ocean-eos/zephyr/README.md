# zephyr/ —— OSAL 的 Zephyr 应用壳

把 `kernel/`（KAL + rtos/zephyr + utils + support）编进 Zephyr 的 `native_sim`，跑 `tests/osal_conformance/test_osal.c`
（与 native / FreeRTOS **同一份**用例，未改一行）。

设计与取舍见 [docs/architecture/14-第三宿主-Zephyr端口.md](../docs/architecture/14-第三宿主-Zephyr端口.md)；
这里只写"怎么跑"。

## 跑

```bash
bash tools/zephyr_build.sh              # 配置 + 构建 + 运行
bash tools/zephyr_build.sh --clean      # 先清 build/zephyr
bash tools/zephyr_build.sh --build      # 只构建不运行
```

预期：

```
*** Booting Zephyr OS build v3.7.1 ***
port caps: 0x0000003F PREEMPT PRIO BLOCKING ISR_API TIMER STAT
PASS 10   FAIL 0   SKIP 1
[app] exit=0
```

SKIP 的那项是 T5（ISR 唤醒延迟），用例本身待 S2 补，不是端口缺陷。

## 前置

- `bash tools/setup_zephyr.sh` 装过 Zephyr 源码与 venv（`~/zephyrproject`）
- **不需要 Zephyr SDK**：native_sim 用主机 gcc
- 板型固定 `native_sim/native/64`（64 位，免 `gcc-multilib`）

## 三个文件各自的作用

| 文件 | 作用 |
|---|---|
| `CMakeLists.txt` | 独立入口；`find_package(Zephyr)` 后把 port + 用例 + `app_main.c` 编进 `app` |
| `prj.conf` | 端口依赖的 Kconfig（优先级档数、线程名、栈水位、custom data） |
| `app_main.c` | 用例的 `main(argc, argv)` 被改名成 `eos_osal_test_main`，这里用确定 argv 包一层 |

## 两个容易踩的坑

1. **不激活 venv 就跑 cmake** → `Python module pyelftools not found`。
   看着像缺包，其实是解释器选错；`tools/zephyr_build.sh` 已自动激活并传
   `-DPython3_EXECUTABLE`。
2. **不传 `-DZEPHYR_TOOLCHAIN_VARIANT=host`** → Zephyr 不会自动选主机工具链，
   而是去找 Zephyr SDK，然后报找不到 `Zephyr-sdkConfig.cmake`。
