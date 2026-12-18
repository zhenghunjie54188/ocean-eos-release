# controller/_skeleton/ —— 新控制器 LL 骨架

复制改名即可开工。完整步骤见 `docs/architecture/15-驱动开发指南.md`。

## 目录里有什么

| 文件 | 用途 |
| --- | --- |
| `_skeleton_gpio_ll.c` | GPIO 的 LL 模板：含四个必答问题的注释模板（前置/超时/回读/ISR）与桩函数 |
| `bundle.json` | 部件声明模板：把 `<soc>` 换成芯片名 |

## 怎么用（以 stm32f4 为例）

```sh
# 1. 建目录并复制
mkdir -p driver/controller/stm32f4
cp driver/controller/_skeleton/_skeleton_gpio_ll.c driver/controller/stm32f4/stm32f4_gpio_ll.c
cp driver/controller/_skeleton/bundle.json       driver/controller/stm32f4/bundle.json

# 2. 全局替换 _skeleton → stm32f4
# 3. 逐条替换桩函数为真实寄存器操作（每个函数头写清四个问题的答案）
# 4. 若还有别的新外设，同样复制一份，把 gpio 换成 i2c/uart/spi/pwm/adc/flash
```

## 新增一个外设要动 3 处（框架零改动，V6-6）

1. **LL 实现**：`controller/<soc>/<soc>_<x>_ll.c`（复制本骨架）
2. **部件声明**：`controller/<soc>/bundle.json` 的 `sources`（已有则自动 glob `*.c`）
3. **板级设备**：`board/targets/<board>.yaml` 加一个 device 项（`path`/`driver`/`role`/`level`/`cfg`）

> 若用 CMake 的 `file(GLOB)`，第 2 处其实零改动；但 `bundle.json` 仍要登记，供裁剪与文档扫描用。

## 不能省的两件事

- **一致性断言**：`tests/driver/test_<x>_ll.c`，同一份断言 host 与目标 LL 各跑一遍。只写 host 就宣称"驱动完成"是门禁 15 拦的事。
- **超时上限**：每个等标志位的循环必须有超时，且上限按最坏合理耗时定（不要写"很大就安全"）。

## 范本

写对了长什么样，看 `controller/stm32f4/stm32f4_gpio_ll.c`（132 行，含回读自检）。
