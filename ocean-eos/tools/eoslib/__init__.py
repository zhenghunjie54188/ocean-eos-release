# -*- coding: utf-8 -*-
"""
eoslib —— OCEAN_eOS 工具的共享库（V0.9 / V9-35 起）

为什么要有这一层：
  V0.9 的裁剪 TUI（`tools/eos trim`）与统一入口（`tools/eos`）必须复用与门禁
  完全相同的规则，不能另写一套（主线 I 的定位：TUI 是外壳，不是新规则来源）。
  于是把三个脚本从「只能当 CLI 跑」改成「可 import 的库」：

    tools/resolve_components.py  →  eoslib.components
    tools/resolve_subsystems.py  →  eoslib.subsystems
    tools/gen_board.py           →  eoslib.board
    （原脚本保留为薄 CLI 包装，命令行参数 / 输出 / 退出码不变）

  新增模块：
    eoslib.project    —— 单一配置载体 config/project.yaml 的读写与总校验
    eoslib.api_index  —— 公共头 → 分组 → 裁剪闭包驱动的 API 索引
    eoslib.tui        —— `eos trim` 四页 TUI（仅 Ubuntu；Windows 暂不支持）
"""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]   # ocean-eos/

__all__ = ["ROOT"]
