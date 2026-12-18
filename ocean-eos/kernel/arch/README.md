# kernel/arch/ —— 指令架构适配层

只放**指令架构**层的东西（D-V5-22），不放芯片相关（启动、时钟树、链接脚本在 `board/mcu/<mcu>/`）。
换芯片不该动这里；换 ISA 才动这里。五个 ISA：`cortex-m4` / `cortex-m33` / `riscv` / `posix` / `xtensa`。

## 每 ISA 一份的能力（4 组符号必须齐平）

| 头 | 符号 | 等级 | 说明 |
| --- | --- | --- | --- |
| `arch_cpup.h` | `arch_cycle_enable` / `arch_cycle_count` | 可选 | 周期计数；`ARCH_HAS_CYCLE_COUNTER=0` 表示本 ISA 未提供（riscv/m33 是预留 stub） |
| `arch_irq.h` | `arch_irq_save/restore/disable/enable` / `arch_isr_active` / `arch_dsb/isb/barrier` | **必需** | 给 panic/HardFault/启动早期这些"不能走 KAL"的场合用 |
| `arch_atomic.h` | `arch_atomic_inc/dec/or/and/cas` | 必需 | 原子读改写；GCC `__atomic_*`（M 系编译为 LDREX/STREX，RISC-V 编译为 AMO/lr-sc） |
| `arch_bits.h` | `arch_clz` / `arch_ctz` | 必需 | 位图遍历/调度器选优先级；0 输入统一返回 32 |

## 等级语义

- **必需**：四个 ISA 都必须给实现。缺失用 `#error` 挡，**不许静默返回 0** —— 那会把"没实现"伪装成"接上了"（V6-3）。
- **可选**：可以用 `ARCH_HAS_* = 0` 声明"本 ISA 未提供"，上层据此降级，不报错。

> **一个例外（V0.6 / V6-3）**：`riscv/arch_irq.h` 的实现是**按编译器目标分支**的。
> `__riscv` 下是真实现（`csrr/csrci mstatus`，M 态）；其他架构（本机 x86 语法检查、
> CI 跨架构头自检）走占位分支并置 `ARCH_RISCV_IRQ_IMPLEMENTED 0`。
> 为什么不用 `#error`：跨架构自检需要"头文件能被任意编译器解析"，与"在某 ISA 上必须真实现"
> 是两个不同的要求，用单一宏会把它们绑死。占位分支只服务于解析检查，**不参与任何产品构建**。

## 约束

1. `arch/` 不 include 任何 RTOS 头，不 include CMSIS，不 include `driver/`、`foundation/`。
2. `arch_irq.h` 的 save/restore 必须 LIFO 配对，key 原样交给 restore，不要自己算状态。
3. 新增能力必须四个 ISA 同时给实现或显式 `#error`（V6-3），防止"编得过但没实现"。

## 齐平怎么验（不是靠人眼）

`tools/check_arch_parity.py`：扫描四个目录的 `arch_*.h`，要求导出的 `static inline` 符号集合
**完全一致**（少一个、多一个都红）。接入 `verify_all.sh` 的 **S1i** 与 `check_all.sh` 的 1h 续。

- 为什么是"完全一致"而不是"至少有"：某个 ISA 多出一个私有 helper，上层一旦用了它，换架构就编不过。
- 为什么按集合比、不按出现次数：`#if defined(__arm__) … #else 占位 … #endif` 让同名函数出现两次
  是故意的（真实现 + 可解析占位），次数不同不代表能力不同。
- 这条只替代 V6-3 里"头文件比对"那半。"编译"那半由 `tools/check_arch_compile.sh`（**S1j**）
  负责：探测 riscv 工具链 → 按 `rv32imac_zicsr_zifencei / rv32imac / rv32ima / rv32i` 顺序试
  -march（GCC 12 起把 zicsr/zifencei 从基础 ISA 拆出）→ 四个头逐个 `-fsyntax-only` +
  一个"17 个符号全被调用"的综合 TU。没装工具链记 SKIP 并打印装法，不假绿。
  **验证状态（2026-12-06）**：编译已验 —— `riscv64-unknown-elf-gcc 10.2.0`、
  `-march=rv32imac -mabi=ilp32`，四个头 + 17 符号综合 TU 全过（S1j）。
  **硬件未验** —— 没上过任何 riscv 板，运行期语义（中断嵌套、mstatus 现场、PLIC）
  仍属未验证；编译通过 ≠ 行为正确。

## 为什么不做上下文切换辅助

FreeRTOS 的 `port.c` 自带汇编切换，这里再加一层只会多一次跳转（D-V6-04）。
KAL 要的上下文切换语义走 `rtos/<os>/`，不经过 `arch/`。
