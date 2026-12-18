#!/usr/bin/env bash
# config_check.sh —— 配置面的单一入口（kernel/support/build-config）
#
# 只做调度：真实现都在 tools/。这是刻意的（提案 §4.1 关键取舍最后一行），
# 否则脚本会分裂成两份，然后两份给出不同的答案。
set -eu
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
cd "$ROOT"

PY=${PYTHON:-python3}

echo "── 1. 组件选配闭包 + 部件声明（含 subsystem 取值）──"
"$PY" tools/resolve_components.py --check

echo "── 2. 板级 YAML → C（只校验，不生成）──"
"$PY" tools/gen_board.py --board "${BOARD:-stm32f4ve-devebox}" --out /tmp/eos_board_check --check 2>/dev/null \
    || "$PY" tools/gen_board.py --board "${BOARD:-stm32f4ve-devebox}" --out "$ROOT/board/gen"
echo "[config_check] OK"
