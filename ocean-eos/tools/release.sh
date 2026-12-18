#!/usr/bin/env bash
# release.sh —— 装配整洁发布包（V0.9 / V9-19；实现见 tools/eoslib/release.py）
#
# 用法：
#   bash tools/release.sh                 # 用仓库根 VERSION 出包到 dist/
#   bash tools/release.sh 1.0.0           # 显式版本（必须与 VERSION 一致：版本单源）
#   bash tools/release.sh 1.0.0 --out DIR
#   bash tools/release.sh 1.0.0 --list    # 只列出入包文件
#
# 产出：dist/ocean-eos-<ver>.tar.gz + .sha256（包内根含 MANIFEST）
# 校验：python3 tools/check_release.py --tar dist/ocean-eos-<ver>.tar.gz [--build]
#
# 发布纪律（立项 §5.1）：本脚本不打标签、不推送、不分发。`v<ver>` 标签与
# `release/vX.Y` 分支只在项目负责人明确指示发布时由人工创建。
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python
exec "$PY" "$ROOT/tools/eoslib/release.py" "$@"
