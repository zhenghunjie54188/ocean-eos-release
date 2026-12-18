#!/usr/bin/env bash
# layout_check.sh —— 分层规则 + KAL 契约一致性的单一入口
set -eu
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
cd "$ROOT"

PY=${PYTHON:-python3}

echo "── 1. 分层依赖（R1/R2/R3）──"
"$PY" tools/check_deps.py

echo "── 2. KAL 契约 vs 各 RTOS 实现（D-V5-17）──"
"$PY" tools/check_kal_abi.py
echo "[layout_check] OK"
