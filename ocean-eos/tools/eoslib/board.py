# -*- coding: utf-8 -*-
"""
board（库）—— board.yaml → C 设备表（迁移自 tools/gen_board.py，V9-35 库化）

规则唯一真值：CLI `tools/gen_board.py` 与 TUI `tools/eos trim` 都走这里。
五条校验（V1–V5）+ V6/V7/V8、cpu_hz 硬校验与产物渲染全部保持原样。

主要入口：
  discover_drivers() -> {driver_name: c_symbol}
  validate(board, drivers) -> [errs]
  render_header(board) / render_devices(board, drivers)
  build(board, drivers, out_dir) -> 写 board.h + board_devices.c
  load_board(name) -> dict   （读 board/targets/<name>.yaml）
"""

from __future__ import annotations

import pathlib
import re

from . import ROOT
from .yamlmini import load_yaml

GEN_DIR = ROOT / "board" / "gen"
TARGETS_DIR = ROOT / "board" / "targets"

# 驱动名 → 生成配置结构体类型。新增器件驱动时必须在这里登记，
# 否则生成器直接报错（不允许"猜一个结构体"）。
DRIVER_CFG_TYPE = {
    "gpio_pin": "hdf_gpio_cfg_t",
    "gpio_led": "led_cfg_t",
    "flash": None,          # None = 该驱动不需要配置结构体（.config = NULL）
    "i2c_bus": "hdf_i2c_cfg_t",
    "sht30": "sht30_cfg_t",
    "pwm": "hdf_pwm_cfg_t",  # V6-6：_skeleton 新增 pwm 时补的登记（yaml 生效的前提）
}

# V0.4 W3：驱动 → 所属逻辑 Host 的控制器类。
DRIVER_HOST_CLASS = {
    "gpio_pin": "gpio",
    "gpio_led": "gpio",          # LED 器件靠角色拿 GPIO 服务，仍属 gpio 域
    "i2c_bus": "i2c",
    "sht30": "i2c",
    "flash": "flash",
    "pwm": "pwm",                # V6-6：pwm 通道设备属 pwm 控制器域
}

HOST_ORDER = ["gpio", "i2c", "spi", "uart", "pwm", "adc", "flash"]

HOST_CLASS_IFACE = {
    "gpio":  "HDF_IFACE_GPIO",
    "i2c":   "HDF_IFACE_I2C",
    "spi":   "HDF_IFACE_SPI",
    "uart":  "HDF_IFACE_UART",
    "pwm":   "HDF_IFACE_PWM",
    "adc":   "HDF_IFACE_ADC",
    "flash": "HDF_IFACE_FLASH",
}

HDF_INIT_MAX = 4


# ─────────────────────────── 驱动发现 ───────────────────────────


def discover_drivers() -> dict:
    """扫描 driver/ 下 `const hdf_driver_entry_t <sym> = { ... .name = "x" ... }`"""
    found = {}
    for f in (ROOT / "driver").rglob("*.c"):
        text = f.read_text(encoding="utf-8", errors="ignore")
        for m in re.finditer(
            r"const\s+hdf_driver_entry_t\s+(\w+)\s*=\s*\{(.*?)\};", text, re.S
        ):
            sym, body = m.group(1), m.group(2)
            nm = re.search(r'\.name\s*=\s*"([^"]+)"', body)
            if nm:
                found[nm.group(1)] = sym
    return found


# ─────────────────────────── Host 归属（V0.4 W3）───────────────────────────


def by_path_lookup(devices):
    """返回 bus 名 → 父设备 dict 的查找器。"""
    index = {}
    for d in devices:
        p = d.get("path")
        if not p:
            continue
        index[p] = d
        index[str(p).strip("/")] = d

    def lookup(bus):
        if bus in index:
            return index[bus]
        for d in devices:
            if str(d.get("path", "")).strip("/").endswith(str(bus)):
                return d
        return None

    return lookup


def host_class_of(d: dict, parent_lookup) -> str:
    """设备所属 host 类：跟随显式 bus 的父设备，否则按驱动映射。"""
    bus = d.get("bus")
    if bus and parent_lookup is not None:
        parent = parent_lookup(bus)
        if parent is not None:
            cls = DRIVER_HOST_CLASS.get(parent.get("driver", ""), "")
            if cls:
                return cls
    return DRIVER_HOST_CLASS.get(d.get("driver", ""), "")


# ─────────────────────────── 引脚 ───────────────────────────
def pin_value(spec: str, aliases: dict, need_keys: set) -> int:
    """引脚 → (port << 8) | pin。

    STM32 风格：'PE0' → 0x0400（端口号占高字节，引脚号 <= 15）。
    ESP32 风格（单端口芯片）：'GPIO2' / 'IO2' / '2' → 0x0002（port=0，pin=GPIO 号，上限 48）。
    """
    if spec in aliases:
        need_keys.add(spec)
        spec = aliases[spec]
    s = str(spec).strip()
    m = re.fullmatch(r"P([A-K])(\d{1,2})", s)
    if m:
        port = ord(m.group(1)) - ord("A")
        num = int(m.group(2))
        if num > 15:
            raise ValueError(f"引脚号超范围：{spec}")
        return (port << 8) | num
    m2 = re.fullmatch(r"(?:GPIO|IO)?(\d{1,2})", s)
    if m2:
        num = int(m2.group(1))
        if num > 48:
            raise ValueError(f"GPIO 号超范围：{spec}（单端口芯片最大 48）")
        return num
    raise ValueError(f"引脚格式非法：{spec!r}（应为 PE0 或 GPIO2 这种形式，或已定义的别名）")


# ─────────────────────────── 校验 ───────────────────────────


def validate(board: dict, drivers: dict) -> list:
    errs = []
    devices = board.get("devices") or []
    if not devices:
        return ["devices 为空：至少需要一个设备"]

    seen_pins = {}
    by_path = {d.get("path"): d for d in devices}

    for i, d in enumerate(devices):
        tag = d.get("path") or f"devices[{i}]"
        missing = [k for k in ("path", "driver", "level") if k not in d]
        if missing:
            for k in missing:
                errs.append(f"{tag}: 缺少必填字段 {k}")
            continue

        drv = d["driver"]
        if drv not in drivers:
            errs.append(f"{tag}: 驱动 {drv!r} 未在源码中注册（V1）")
        if drv not in DRIVER_CFG_TYPE:
            errs.append(f"{tag}: 驱动 {drv!r} 未在 DRIVER_CFG_TYPE 登记配置结构体")

        lvl = d["level"]
        if not (0 <= int(lvl) <= HDF_INIT_MAX):
            errs.append(f"{tag}: init_level {lvl} 超出 0..{HDF_INIT_MAX}（V4）")

        bus = d.get("bus")
        if bus:
            parent = by_path.get(bus) or next(
                (x for x in devices if str(x.get("path", "")).strip("/").endswith(bus)), None
            )
            if parent is None:
                errs.append(f"{tag}: bus {bus!r} 不存在（V2）")
            elif int(parent.get("level", 0)) >= int(lvl):
                errs.append(
                    f"{tag}: bus {bus!r} 的 init_level({parent.get('level')}) 必须小于自身({lvl})（V2）"
                )

        addr = d.get("bus_addr")
        if addr is not None and not (0 <= int(addr) <= 0x7F):
            errs.append(f"{tag}: bus_addr 0x{int(addr):X} 超出 7 位 I2C 范围（V3）")

        cfg = d.get("cfg") or {}
        if "pin" in cfg:
            try:
                pv = pin_value(cfg["pin"], board.get("pin_aliases") or {}, set())
            except ValueError as e:
                errs.append(f"{tag}: {e}")
            else:
                if pv in seen_pins:
                    errs.append(f"{tag}: 引脚与 {seen_pins[pv]} 重复占用（V5）")
                seen_pins[pv] = tag

        # V6（V0.4 W3）：设备必须能归到某个 host 类
        if not host_class_of(d, by_path_lookup(devices)):
            errs.append(f"{tag}: 驱动 {drv!r} 未在 DRIVER_HOST_CLASS 登记所属 host（V6）")

    # V8：角色引用闭合 —— cfg 里引用的 role 必须有设备真的提供。
    provided = {str(d.get("role")) for d in devices if d.get("role")}
    for d in devices:
        tag = d.get("path") or "?"
        cfg = d.get("cfg") or {}
        for key in ("bus_role", "gpio_role"):
            ref = cfg.get(key)
            if ref and str(ref) not in provided:
                errs.append(
                    f"{tag}: cfg.{key}={ref!r} 没有设备提供该角色（V8）"
                    f" —— 本板已提供的角色：{', '.join(sorted(provided)) or '（无）'}"
                )

    # V7（V0.4 W3）：hosts 段只允许已知控制器类 + public/none 两种策略
    host_cfg = board.get("hosts") or {}
    if isinstance(host_cfg, dict):
        for cls, cfg in host_cfg.items():
            if cls not in HOST_CLASS_IFACE:
                errs.append(f"hosts.{cls}: 未知控制器类（可选：{', '.join(HOST_ORDER)}）")
                continue
            pol = str((cfg or {}).get("policy", "public")).lower() if isinstance(cfg, dict) else "public"
            if pol not in ("public", "none"):
                errs.append(f"hosts.{cls}.policy 只能是 public / none，实为 {pol!r}")

    # 真实 MCU 板必须写 cpu_hz。
    mcu = str(board.get("mcu", "host"))
    if mcu != "host":
        try:
            cpu_hz = int(board.get("cpu_hz", 0))
        except (TypeError, ValueError):
            cpu_hz = 0
        if cpu_hz <= 0:
            errs.append(
                f"{board.get('board', '?')}: mcu={mcu}，但 cpu_hz 缺失或为 0 —— "
                "SysTick 重载值会下溢成 0xFFFFFFFF，tick 永不触发"
                "（启动日志仍然全绿，任务却从未被调度）"
            )

    return errs


# ─────────────────────────── 代码生成 ───────────────────────────


def render_header(board: dict) -> str:
    name = board.get("board", "unknown")
    aliases = board.get("pin_aliases") or {}
    out = [
        "/*",
        f" * board.h —— 由 tools/gen_board.py 从 board/targets/{name}.yaml 生成，**请勿手改**",
        " *",
        " * 改引脚请改 YAML 后重新生成：python tools/gen_board.py --board " + name,
        " */",
        "",
        "#ifndef BOARD_H",
        "#define BOARD_H",
        "",
        f'#define BOARD_NAME "{name}"',
        f'#define BOARD_MCU  "{board.get("mcu", "host")}"',
        f'#define BOARD_HSE_HZ {int(board.get("hse_hz", 0))}u   /* 外部晶振；待核时改 YAML */',
        f'#define BOARD_CPU_HZ {int(board.get("cpu_hz", 0))}u   /* 系统主频；FreeRTOS 用它算 tick */',
        "",
        "/* 引脚：值为 (port << 8) | pin */",
    ]
    mcu_name = str(board.get("mcu", "host"))
    for alias in aliases:
        pv = pin_value(alias, aliases, set())
        if mcu_name.lower().startswith("esp"):
            comment = f"GPIO{pv & 0xFF}"
        else:
            port = chr((pv >> 8) + ord("A"))
            comment = f"P{port}{pv & 0xFF}"
        out.append(f"#define PIN_{alias:<12} 0x{pv:04X}u   /* {comment} */")

    out += [
        "",
        "/* 注册本板的驱动与设备；必须在 hdf_init() 之前调用 */",
        "int board_register(void);",
        "",
        "#endif /* BOARD_H */",
        "",
    ]
    return "\n".join(out)


def _c_str(v) -> str:
    return '"' + str(v).replace('"', '\\"') + '"'


def render_devices(board: dict, drivers: dict) -> str:
    name = board.get("board", "unknown")
    devices = board.get("devices") or []
    aliases = board.get("pin_aliases") or {}
    lines = [
        "/*",
        f" * board_devices.c —— 由 tools/gen_board.py 从 board/targets/{name}.yaml 生成，请勿手改",
        " */",
        "",
        "#include <stddef.h>",
        "",
        '#include "driver_framework.h"',
        '#include "board.h"',
        "",
    ]

    # 驱动外部声明
    syms = sorted({drivers[d["driver"]] for d in devices})
    for s in syms:
        lines.append(f"extern const hdf_driver_entry_t {s};")
    lines.append("")

    # 配置结构
    for i, d in enumerate(devices):
        cfg = d.get("cfg") or {}
        drv = d["driver"]
        ctype = DRIVER_CFG_TYPE[drv]
        name_c = f"cfg_{i}"
        if ctype is None:
            continue                     # 无配置结构体
        if drv == "gpio_pin":
            pin_spec = cfg.get("pin", "")
            if str(pin_spec) in aliases:
                pin_expr = f"PIN_{pin_spec}"
            else:
                pv = pin_value(str(pin_spec), aliases, set())
                pin_expr = f"0x{pv:04X}u"
            mode = "HDF_GPIO_OUT" if str(cfg.get("mode", "out")) in ("out", "1", "true") else "HDF_GPIO_IN"
            pull = {
                "none": "HDF_GPIO_PULL_NONE",
                "up": "HDF_GPIO_PULL_UP",
                "down": "HDF_GPIO_PULL_DOWN",
            }.get(str(cfg.get("pull", "none")).lower(), "HDF_GPIO_PULL_NONE")
            lines += [
                f"static const {ctype} {name_c} = {{",
                f"    .pin  = {pin_expr},",
                f"    .mode = {mode},",
                f"    .pull = {pull},",
                "};",
                "",
            ]
        elif drv == "i2c_bus":
            lines += [
                f"static const {ctype} {name_c} = {{",
                f"    .speed_hz = {int(cfg.get('speed_hz', 100000))}u,",
                "};",
                "",
            ]
        elif drv == "sht30":
            lines += [
                f"static const {ctype} {name_c} = {{",
                f"    .bus_role  = {_c_str(cfg.get('bus_role', ''))},",
                f"    .sample_ms = {int(cfg.get('sample_ms', 1000))}u,",
                "};",
                "",
            ]
        elif drv == "gpio_led":
            lines += [
                f"static const {ctype} {name_c} = {{",
                f"    .gpio_role  = {_c_str(cfg.get('gpio_role', ''))},",
                f"    .active_low = {int(bool(cfg.get('active_low', 0)))}u,",
                "};",
                "",
            ]
        elif drv == "pwm":
            lines += [
                f"static const {ctype} {name_c} = {{",
                f"    .channel       = {int(cfg.get('channel', 0))}u,",
                f"    .freq_hz       = {int(cfg.get('freq_hz', 1000))}u,",
                f"    .duty_permille = {int(cfg.get('duty_permille', 0))}u,",
                "};",
                "",
            ]
        else:
            raise SystemExit(f"内部错误：{drv} 缺少 codegen 分支")

    # ── 设备表：按 host 分组（V0.4 W3）──
    hosts: dict = {}
    for i, d in enumerate(devices):
        hosts.setdefault(host_class_of(d, by_path_lookup(devices)), []).append(i)

    ordered = [c for c in HOST_ORDER if c in hosts]
    ordered += sorted(c for c in hosts if c not in HOST_ORDER)   # 兜底，避免产物不可复现
    host_policy = board.get("hosts") or {}

    for cls in ordered:
        idxs = sorted(hosts[cls], key=lambda i: (int(devices[i]["level"]), i))
        lines.append(f"static const hdf_device_desc_t host_{cls}_devices[] = {{")
        for i in idxs:
            d = devices[i]
            bus = d.get("bus")
            bus_expr = _c_str(bus) if bus else "NULL"
            role = d.get("role")
            role_expr = _c_str(role) if role else "NULL"
            ctype = DRIVER_CFG_TYPE[d["driver"]]
            cfg_expr = "NULL" if ctype is None else f"&cfg_{i}"
            lines.append(
                f"    {{ .path = {_c_str(d['path'])}, .driver = {_c_str(d['driver'])}, "
                f".bus = {bus_expr}, .role = {role_expr}, "
                f".bus_addr = {int(d.get('bus_addr', 0))}u, "
                f".init_level = {int(d['level'])}u, "
                f".required = {int(bool(d.get('required', 0)))}u, "
                f".config = {cfg_expr} }},"
            )
        lines += ["};", ""]

    lines.append("/* 一类控制器一个 host：host 内按 init_level probe，host 之间按本表顺序 */")
    lines.append("static const hdf_host_t board_hosts[] = {")
    for cls in ordered:
        pol = "none" if str((host_policy.get(cls) or {}).get("policy", "public")).lower() == "none" \
              else "public"
        pol_macro = "HDF_POLICY_NONE" if pol == "none" else "HDF_POLICY_PUBLIC"
        lines.append(
            f'    {{ .name = "host.{cls}", .controller_class = {HOST_CLASS_IFACE[cls]}, '
            f'.devices = host_{cls}_devices, .device_count = {len(hosts[cls])}u, '
            f'.policy = {pol_macro} }},'
        )
    lines += ["};", ""]

    lines += [
        "int board_register(void)",
        "{",
        "    int rc;",
        "",
        "    /* 驱动：只注册本板用到的，未用到的驱动不该占 Flash */",
    ]
    seen = set()
    for d in devices:
        s_ = drivers[d["driver"]]
        if s_ in seen:
            continue
        seen.add(s_)
        lines.append(f"    rc = hdf_driver_register(&{s_});")
        lines.append("    if (rc != HDF_OK) return rc;")
    lines += [
        "",
        "    /* Host 注册同时把它带的设备一起登记（V0.4 W3），不要再单独注册设备 */",
        "    for (unsigned i = 0; i < (unsigned)(sizeof(board_hosts) / sizeof(board_hosts[0])); i++) {",
        "        rc = hdf_host_register(&board_hosts[i]);",
        "        if (rc != HDF_OK) return rc;",
        "    }",
        "    return HDF_OK;",
        "}",
        "",
    ]
    return "\n".join(lines)


# ─────────────────────────── 入口 ───────────────────────────


def board_yaml_path(name: str) -> pathlib.Path:
    return TARGETS_DIR / f"{name}.yaml"


def load_board(name: str) -> dict:
    """读 board/targets/<name>.yaml；不存在时抛 FileNotFoundError。"""
    p = board_yaml_path(name)
    if not p.is_file():
        raise FileNotFoundError(f"找不到板级描述 {p}")
    return load_yaml(p)


def list_boards() -> list:
    return sorted(p.stem for p in TARGETS_DIR.glob("*.yaml"))


def build(board: dict, drivers: dict, out_dir: pathlib.Path) -> None:
    out_dir = pathlib.Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "board.h").write_text(render_header(board), encoding="utf-8", newline="\n")
    (out_dir / "board_devices.c").write_text(
        render_devices(board, drivers), encoding="utf-8", newline="\n"
    )
