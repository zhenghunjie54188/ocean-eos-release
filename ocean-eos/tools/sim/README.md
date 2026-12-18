# tools/sim —— 双通道仿真（V0.5 W0）

只做一件事：**让 ARM 固件真的被执行一次**。

在此之前，`build/freertos/eos_app.elf` 从 V0.3 起只被 `size_budget.py` 量过段大小，
启动链路、向量表、时钟树、newlib 桩一次都没跑过。跑在 PC 上的 ctest 验证不了这些——
那一侧 `host_*_ll.c` 用内存变量假装寄存器。

## 两个工具分工不同，都要跑

| | QEMU | Renode |
|---|---|---|
| 作用 | 冒烟：ELF 能不能起来 | 真验证：外设行为 + flash 可写 |
| 能验 | 向量表、复位、时钟、调度、USART1 输出 | 上面全部 + GPIO/I2C/SPI/ADC + flash 编程 |
| 不能验 | 任何外设（无模型） | 微秒级时序、电气特性 |
| 成本 | 一条 apt install | 约 500 MB（.NET） |

## QEMU

```bash
sudo apt install qemu-system-arm          # 一次
cd ~/OCEAN_eOS/ocean-eos
bash tools/sim/run_qemu.sh
```

### 机型：两台都可用，脚本自动挑

| 机型 | SoC | flash / RAM | QEMU 版本 |
|---|---|---|---|
| `olimex-stm32-h405` | STM32F405（Cortex-M4F） | 512K / 128K+64K | **>= 7.1** |
| `netduinoplus2` | STM32F405（Cortex-M4F） | 1024K / 192K | **>= 4.2** |

`netduinoplus2` 不是 F2 —— **netduino2 才是 F205**，`netduinoplus2` 是 F405。
QEMU 的 `stm32f405_soc` 把 `serial_hd(i)` 挂到 `usart_addr[i]`，而 `usart_addr[0] = 0x40011000`
正是 **USART1**，与固件 `console.c` 一致。所以老版本 QEMU 用 `netduinoplus2` 就能跑，
不必等 7.1。

手动指定：`EOS_QEMU_MACHINE=netduinoplus2 bash tools/sim/run_qemu.sh`

### 预期：QEMU 里时钟一定会回退 HSI 16 MHz

QEMU 的 `stm32f405_soc` 把 **RCC 建成 unimplemented device**（读回 0、写被丢弃）。
所以 `SystemInit()` 等 HSE/PLL 就绪会超时（200 万次自旋后放弃），走固件里的回退分支：
**HSI 16 MHz 继续跑，日志照常输出**。这不是 bug —— 固件的回退设计在这里正好救了场。

同理：GPIO 是 unimplemented，`console_init()` 里的 PA9/PA10 配置写入被忽略，但 USART1
本身是**真模型**（`stm32f2xx_usart`），`SR` 的 TXE 常置位，`DR` 写入直通 chardev。所以能出字。

判据：出现下面任一行即 PASS。

```
=== Ocean_eOS demo (board=stm32f4ve-devebox) ===
[boot] 服务 N/N  设备 N  任务 N  栈总量 N B
```

（`N` 是实际值，不要对数字有预期；只要这两行出现，说明从复位到调度器起来的整条链路是通的。）

脚本跑 10 秒后自动结束（固件是死循环，不会自己退），日志留在 `/tmp/eos_qemu.log`。

## 判据不是"看到一行字"：check_boot.py

`run_qemu.sh` / `run_renode.sh` 抓完日志会调 `tools/sim/check_boot.py`，把那一行 `[boot]`
拆成 9 条断言：

| 断言 | 为什么 |
|---|---|
| demo 标题已打印 | 确实进到了 `main` |
| 服务 `A/B` 且 `A == B` | 有服务没起来会被这行抓出来 |
| 设备数 == `board/gen/board_devices.c` 的条目数 | 表里 5 个设备，只 probe 了 3 个就是有问题 |
| 任务数 ≥ 1 | 调度器没起就不会有任务 |
| `0 < 栈总量 ≤ 24 KB` | 与 `fnd_boot_summary` 的告警线一致 |
| 无 `hdf_init 返回 <错误码>` | required 设备缺失会打这一行 |
| 无"栈总量偏高"告警 | — |
| 无 `HardFault` / `assert` / `panic` / `stack overflow` | 跑起来了但崩过 |

只 grep 一个 `[boot]` 的话，"执行到了打印语句"会被当成"跑对了"——这两件事差得很远。
单独跑也可以：

```bash
python3 tools/sim/check_boot.py /tmp/eos_qemu.log --devices 5
```

## Renode

安装（不进仓库，装在哪都行）：

```bash
# 从 https://github.com/renode/renode/releases 取 linux-portable.tar.gz
tar xzf renode-*.linux-portable.tar.gz
./renode_*/renode --version
```

运行（**必须在 ocean-eos/ 根目录**，脚本里的 ELF 是相对路径）：

```bash
cd ~/OCEAN_eOS/ocean-eos
/path/to/renode -e "include @tools/sim/eos.resc"
```

会弹出两个窗口：`usart1` 分析器与 UART 终端。判据同 QEMU。

## 排错表

| 现象 | 首先怀疑 | 动作 |
|---|---|---|
| 脚本报"没有可用的 STM32F4 机型" | QEMU 太老（<4.2）或打包精简 | `qemu-system-arm -machine help \| grep -iE 'stm|netduino'` 确认后 `EOS_QEMU_MACHINE=` 指定 |
| QEMU 完全无输出，且向量表预检通过 | 启动链路（不是串口映射） | 加 `-d int,guest_errors -D /tmp/qemu_int.log`，看是否 HardFault |
| QEMU 有输出但停在半句 | 时钟/中断未到 | 同上；注意 QEMU 里必然是 16 MHz HSI |
| 向量表预检报"初始 SP 不在 SRAM" | 链接脚本或启动文件 | 先查 `board/mcu/stm32f4/stm32f407.ld` 的 ORIGIN/LENGTH |
| Renode 窗口空白 | 分析器挂错串口 | 平台文件里 UART 名可能是 `usart2`，改 `showAnalyzer` 那一行 |
| Renode 报平台文件找不到 | 版本差异 | `ls platforms/boards \| grep stm32f4` 找实际文件名 |
| 两边都无输出 | 启动链路 | 用 GDB 连、单步 `Reset_Handler`，先确认 SP/PC 正确 |

`board/mcu/stm32f4/console.c` 有 2,000,000 次空转保护：TXE 一直不来就**丢字符而不是卡死**。
所以"有日志但缺几行"通常不是 bug，是仿真器没及时置 TXE。

`run_qemu.sh` 在调 QEMU 之前会先用 `objdump` 读向量表做两道预检（`[0]` 初始 SP 必须在
`0x20xxxxxx`、`[1]` Reset_Handler 必须在 `0x080xxxxx`）。预检不过就直接判固件有问题，
不会把"链接脚本错了"误报成"仿真器不支持"。

## 边界（必须写清，否则会被当成验证过了）

- QEMU 的 `olimex-stm32-h405` 是 F405：flash 512K / SRAM 128K / CCM 64K，与 F407VE 布局一致，
  但**外设实例与真实芯片不同**。它只回答"能不能跑"。
- Renode 的 `stm32f4_discovery-kit` 是 F407VG（1 MB flash），比本板大。**不要用它的容量外推本板**。
- 两者都不验：I2C 上拉、微秒级时序、功耗、真实性能。
- 上板验证仍是 V0.6 的事（无硬件）。

## 可删性

本目录**不参与 CMake、不在 `check_all.sh` 的 8 步里**。整个 `tools/sim/` 删掉，
构建与门禁零影响——这也是 D-V5-1 的边界：脚本入库只为"怎么跑"有唯一出处。
