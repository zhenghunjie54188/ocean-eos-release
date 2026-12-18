#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_boot.py —— 判读仿真器的启动日志（S4 的证据强度靠它）

为什么不在脚本里 grep 一个 `[boot]` 就算过：
  那个标记只能证明"执行到了打印语句"。服务数是否超出容量、设备表是否完整、
  栈是否超预算、有没有 HardFault —— 都在同一行日志里，全是现成的字节，
  不读就等于把"能跑起来"和"跑对了"混为一谈。

用法：
  python3 tools/sim/check_boot.py /tmp/eos_qemu.log
  python3 tools/sim/check_boot.py /tmp/eos_qemu.log --devices 5 --max-stack 24576
  python3 tools/sim/check_boot.py /tmp/renode.log --quiet
  python3 tools/sim/check_boot.py --selftest     # 用内置假日志验断言逻辑

退出码：0 全部断言通过 / 1 有问题 / 2 输入不可用
"""

import argparse
import re
import sys

TITLE_RE = re.compile(r"===\s*Ocean_eOS demo")
BOOT_RE = re.compile(
    r"\[boot\]\s*服务\s*(\d+)\s*/\s*(\d+)\s+设备\s*(\d+)\s+任务\s*(\d+)\s+栈总量\s*(\d+)\s*B")
# SAMGR 登记数（V0.7 起另起一行）。为什么不并进上一行：
# 两行的分母语义不同 —— 上一行是服务总线容量，这一行是 SAMGR 槽位数。
SA_RE = re.compile(r"\[boot\]\s*SA\s*(\d+)\s*/\s*(\d+)")
# backtrace 自检（V6-4）：启动 summary 抓一次返回地址链深度，ARM 上应 ≥3 层
BT_RE = re.compile(r"\[bt\]\s*depth\s*=\s*(\d+)")
T_MS_RE = re.compile(r"\[boot\]\s*t_ms\s*=\s*(\d+)")
FAIL_BOOT_RE = re.compile(r"\[boot\]\s*hdf_init 返回\s*(-?\d+)")
BAD_RE = re.compile(
    r"HardFault|UsageFault|BusFault|MemManage|assertion .* failed|"
    r"osal_panic|panic:|stack overflow|\[fault\]", re.IGNORECASE)
STACK_WARN_RE = re.compile(r"栈总量\s*(\d+)\s*B 偏高")


# 自测用的三段假日志：正常 / 多种故障 / 空。
# 工具本身没有测试的话，它会安静地坏掉 —— 然后"全绿"变成一句空话。
# 注意 A/B 的语义：A = 已注册服务数，B = 容量上限（SAMGR_MAX=32，V0.7 起），
# 不是"就绪数/总数"。
SELFTEST_GOOD = """=== Ocean_eOS demo (board=stm32f4ve-devebox) ===
[boot] 服务 4/32  设备 5  任务 3  栈总量 6144 B
[boot] SA 4/32
[bt] depth=5
[boot] t_ms=12
[loop] alive
"""
SELFTEST_BAD = """=== Ocean_eOS demo (board=stm32f4ve-devebox) ===
[HardFault] CFSR=0x00008200
[boot] 服务 25/24  设备 0  任务 1  栈总量 30000 B
[boot] SA 33/32
[bt] depth=1
[boot] t_ms=12
[boot] hdf_init 返回 -103：有 required 设备缺失，应进入安全模式
"""


def _selftest() -> int:
    import tempfile
    import os
    cases = [
        ("good", SELFTEST_GOOD, ["--devices", "5"], 0),
        ("bad",  SELFTEST_BAD,  ["--devices", "5"], 1),
        ("empty", "",           [],                 2),
    ]
    fails = 0
    for name, text, extra, want in cases:
        path = os.path.join(tempfile.gettempdir(), f"eos_bootcheck_{name}.log")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        rc = run([path] + extra + ["--quiet"])
        ok = (rc == want)
        print(f"  {'✓' if ok else '✗'} {name}: rc={rc}（期望 {want}）")
        if not ok:
            fails += 1
    print(f"[boot-check] selftest {'PASS' if fails == 0 else 'FAIL'}"
          f"（{len(cases) - fails}/{len(cases)}）")
    return 0 if fails == 0 else 1


def run(argv) -> int:
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("log", nargs="?")
    ap.add_argument("--devices", type=int, default=None,
                    help="期望的设备数（取自 board yaml）；不给则只要求 ≥1")
    ap.add_argument("--max-stack", type=int, default=24 * 1024,
                    help="线程栈总量上限（默认 24576，与 fnd_boot_summary 的告警线一致）")
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args(argv)      # 必须传 argv：自测会递归调用 run()，
                                    # 用默认的 sys.argv 会一直读到外面的 --selftest

    if args.selftest:
        return _selftest()
    if not args.log:
        ap.print_help()
        return 2

    try:
        with open(args.log, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError as e:
        print(f"[boot-check] 读不到日志：{e}")
        return 2
    if not text.strip():
        print(f"[boot-check] 日志为空：{args.log}")
        return 2

    checks = []          # (ok, 说明)

    checks.append((bool(TITLE_RE.search(text)), "demo 标题已打印（固件进到 main）"))

    m = BOOT_RE.search(text)
    if not m:
        checks.append((False, "缺 `[boot] 服务 A/B 设备 N 任务 N 栈总量 N B` 这一行"))
    else:
        svc_up, svc_cap, devs, tasks, stack = (int(x) for x in m.groups())
        # A = 已注册服务数，B = 容量上限（fnd_service_capacity() 转发 SAMGR_MAX=32）。
        # 上一版判 A == B（要求把容量填满）—— 容量是上限不是目标，这条判据恒假：
        # 实测 [boot] 服务 0/24，0 != 24，S4 永远红。
        # 真正要防的是"超过容量"（注册表溢出 = 有人绕过了 ID/名字校验）。
        checks.append((svc_up <= svc_cap,
                       f"服务数 {svc_up} 未超容量 {svc_cap}"
                       + ("" if svc_up <= svc_cap else "（注册表溢出）")))
        checks.append((devs >= 1, f"设备数 {devs} ≥ 1"))
        if args.devices is not None:
            checks.append((devs == args.devices,
                           f"设备数与板级表一致：{devs} == {args.devices}"))
        checks.append((tasks >= 1, f"任务数 {tasks} ≥ 1"))
        checks.append((0 < stack <= args.max_stack,
                       f"线程栈总量 {stack} B 在 (0, {args.max_stack}] 内"))

    # SAMGR 登记数（V0.7 / V7-3）：立项书 §1 的判据就是这个数字。
    # 至少要 1 个（samgr/ipc/base 在核心底座里恒注册），且不得超槽位。
    msa = SA_RE.search(text)
    if not msa:
        checks.append((False, "缺 `[boot] SA A/B`（SAMGR 登记数未输出，V0.7 起必有）"))
    else:
        sa_up, sa_cap = (int(x) for x in msa.groups())
        checks.append((sa_up >= 1 and sa_up <= sa_cap,
                       f"SAMGR {sa_up}/{sa_cap}：至少 1 个服务已登记且未超槽位"))
        if sa_cap <= 0:
            checks.append((False, "SAMGR 容量为 0（samgr_capacity() 异常）"))

    # backtrace 自检（V6-4）：ARM 上帧指针链要能抓到 ≥3 层返回地址。
    # 注：本判据针对默认全开构建（EOS_KCOMP_BACKTRACE=ON）；裁掉 backtrace 的构建
    # 会在 bringup 打 depth=0，不应拿本脚本断言（裁剪矩阵不跑 check_boot）。
    mbt = BT_RE.search(text)
    if not mbt:
        checks.append((False, "缺 `[bt] depth=N`（backtrace 自检未输出）"))
    else:
        depth = int(mbt.group(1))
        checks.append((depth >= 3, f"backtrace 深度 {depth} ≥ 3 层"))

    # C6 / G-4：启动耗时打点必须存在且 < 500 ms
    mtms = T_MS_RE.search(text)
    if not mtms:
        checks.append((False, "缺 `[boot] t_ms=N`（启动耗时打点未输出）"))
    else:
        tms = int(mtms.group(1))
        if tms == 0:
            # QEMU 的 Cortex-M4 模型不实现 DWT CYCCNT：只能证明打点存在，
            # 不能拿 0 当"实测通过"（C6 数值需真机或支持 DWT 的仿真器）。
            checks.append((True, "启动耗时打点已输出（t_ms=0：本环境 DWT 未计数，"
                                 "不据此判定 C6）"))
        else:
            checks.append((tms < 500, f"启动耗时 {tms} ms < 500 ms（C6）"))

    checks.append((not FAIL_BOOT_RE.search(text),
                   "没有 `hdf_init 返回 <错误码>`（required 设备未缺失）"))
    checks.append((not STACK_WARN_RE.search(text), "没有栈总量偏高告警"))

    bad = BAD_RE.search(text)
    checks.append((bad is None,
                   "无异常/断言字样" + ("" if bad is None else f"（命中：{bad.group(0)}）")))

    ok = all(c[0] for c in checks)
    if not args.quiet:
        for good, desc in checks:
            print(f"  {'✓' if good else '✗'} {desc}")
    print(f"[boot-check] {'PASS' if ok else 'FAIL'}"
          f"（{sum(1 for c in checks if c[0])}/{len(checks)} 项）  {args.log}")
    return 0 if ok else 1


def main() -> int:
    return run(sys.argv[1:])


if __name__ == "__main__":
    sys.exit(main())
