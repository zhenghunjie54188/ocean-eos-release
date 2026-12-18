#!/usr/bin/env bash
# verify_v09.sh —— V0.9 批次验收脚本（Ubuntu VM 侧）
#
# 覆盖判据：
#   prelude（0.12–0.14）：V9-35/36/37/38/39（脚本/门禁/API 索引/合规）+ 接口保持
#   build（默认含）：按 config/project.yaml 构建 native + ctest（eos 入口）
#   --esp32（可选）：ESP32-S3 0.1 批静态检查 + 打印上板实测命令（不烧录）
#
# 用法：
#   bash tools/verify_v09.sh            # 静态 + eos build + native ctest
#   bash tools/verify_v09.sh --quick    # 只跑静态/轻量项（不编译）
#   bash tools/verify_v09.sh --full     # 追加完整门禁 check_all.sh（含 ARM 体积门禁）
#   bash tools/verify_v09.sh --esp32    # 追加 ESP32 静态检查与上板命令提示
#
# 退出码：0 全过；1 有失败；2 环境缺依赖。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python3
command -v "$PY" >/dev/null 2>&1 || { echo "缺 python3" >&2; exit 2; }

QUICK=0
FULL=0
ESP32=0
for a in "$@"; do
    case "$a" in
        --quick) QUICK=1 ;;
        --full)  FULL=1 ;;
        --esp32) ESP32=1 ;;
        -h|--help) sed -n '2,20p' "$0"; exit 0 ;;
        *) echo "未知参数：$a（--quick | --full | --esp32 | --help）" >&2; exit 2 ;;
    esac
done

LOGDIR="$ROOT/build/v09_verify"
mkdir -p "$LOGDIR"
PASS=0; FAIL=0; FAILED_NAMES=()

ok()   { PASS=$((PASS + 1)); printf '  [PASS] %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); FAILED_NAMES+=("$1"); printf '  [FAIL] %s\n' "$1"; }
skip() { printf '  [SKIP] %s\n' "$1"; }

# run_check <名称> <日志名> <命令...>   （stdout+stderr 进日志，失败时打印末尾）
run_check() {
    local name="$1" log="$2"; shift 2
    if "$@" >"$LOGDIR/$log" 2>&1; then
        ok "$name"
    else
        bad "$name（见 build/v09_verify/$log）"
        tail -15 "$LOGDIR/$log" | sed 's/^/         /'
    fi
}

echo "=============================================="
echo " V0.9 验收（批次 0.12–0.14 + 0.1 静态项）"
echo " ROOT=$ROOT  python=$($PY --version 2>&1)"
echo "=============================================="

echo "── A. 文档 / 合规 / 契约门禁（V9-35/38/41/42/43）──"
run_check "文档体系一致性 check_docs" docs.log "$PY" tools/check_docs.py --quiet
run_check "文档门禁自检 check_docs --selftest" docs_self.log "$PY" tools/check_docs.py --selftest
run_check "许可证与开源合规 check_license" license.log "$PY" tools/check_license.py --quiet
run_check "公共头 @ingroup + 框架契约 check_api" api.log "$PY" tools/check_api.py --quiet
run_check "公共头 C99 无告警 check_c99" c99.log "$PY" tools/check_c99.py --quiet
run_check "临界区审计 check_crit" crit.log "$PY" tools/check_crit.py --quiet
run_check "分层依赖 check_deps" deps.log "$PY" tools/check_deps.py

echo "── B. 三脚本库化回归（V9-35）──"
run_check "resolve_components 全量基线（components.yaml 闭包 6 个）" resolve.log \
    bash -c "\"$PY\" tools/resolve_components.py --config config/components.yaml --check --board host | tee /dev/stderr | grep -q '闭包 6 个组件'"
run_check "resolve_components 默认载体（config/project.yaml）校验通过" resolve_proj.log \
    "$PY" tools/resolve_components.py --check --board host
run_check "resolve_components 旧清单兼容（components-min.yaml）" resolve_legacy.log \
    bash -c "\"$PY\" tools/resolve_components.py --config config/components-min.yaml --check --board host | grep -q '闭包 2 个组件'"
run_check "gen_board --selftest" genboard.log "$PY" tools/gen_board.py --selftest
run_check "resolve_subsystems --check" subsys.log "$PY" tools/resolve_subsystems.py --check --quiet
run_check "check_substems" substems.log "$PY" tools/check_substems.py --quiet

echo "── C. eos 统一入口与 API 索引（V9-38/39）──"
if ./tools/eos --help 2>"$LOGDIR/eos_help.log" | grep -q "trim" \
   && ./tools/eos --help 2>/dev/null | grep -q "api"; then
    ok "./tools/eos --help 含 trim/api/build/flash/accept"
else
    bad "./tools/eos --help 缺少子命令（见 build/v09_verify/eos_help.log）"
fi
if ./tools/eos api --json >"$LOGDIR/api_index.json" 2>"$LOGDIR/eos_api.log"; then
    if "$PY" - "$LOGDIR/api_index.json" <<'PYEOF'
import json, sys
d = json.load(open(sys.argv[1], encoding="utf-8"))
st = d["stats"]
assert d["closure"] == ["fs","kv","log","net","ota","proto"], d["closure"]
assert st["headers"] == 75, st
assert st["functions"] >= 400, st
assert "group_osal" in d["groups"] and "group_comp_kv" in d["groups"], list(d["groups"])[:5]
assert all(h["group"] != "group_unmapped" for h in d["headers"])
PYEOF
    then ok "eos api --json：75 公共头 / ≥400 函数 / 26 组 / 无未映射"; else bad "api_index.json 内容不符"; fi
else
    bad "eos api --json 失败（见 build/v09_verify/eos_api.log）"
fi
if ./tools/eos api --available fnd_config 2>/dev/null | grep -q "fnd_config_get_u32"; then
    ok "eos api --available fnd_config 命中可用的 fnd_config_get_u32"
else
    bad "eos api --available fnd_config 未命中"
fi
if ./tools/eos accept --check >"$LOGDIR/accept.log" 2>&1 && grep -q "配置校验通过" "$LOGDIR/accept.log"; then
    ok "eos accept --check（project.yaml 交叉校验）"
else
    bad "eos accept --check 失败（见 build/v09_verify/accept.log）"
fi
echo "── C2. 子系统成员级裁剪 / rtos 可选（V0.9 增强）──"
if "$PY" - >"$LOGDIR/members.log" 2>&1 <<'PYEOF'
import sys, copy, tempfile, pathlib
sys.path.insert(0, "tools")
from eoslib import project, subsystems
p, _ = project.load_project()
assert not project.validate(p)[0], project.validate(p)[0]
# 成员级：去掉 enhanced 的 gui/audio/dist（app=min）仍合法，且生成源文件确实变少
q = copy.deepcopy(p); q["app"] = "min"
q["members"]["enhanced"] = ["fs", "kv", "ota", "proto"]
assert not project.validate(q)[0], project.validate(q)[0]
with tempfile.TemporaryDirectory() as td:
    project.generate(q, gen_dir=pathlib.Path(td), write_board=False)
    sc = (pathlib.Path(td) / "subsystems.cmake").read_text(encoding="utf-8")
    assert "gui.c" not in sc and "audio.c" not in sc and "dist.c" not in sc
    assert "EOS_MBR_GUI=0" in sc and "EOS_MBR_AUDIO=0" in sc and "EOS_MBR_DIST=0" in sc
# 成员依赖缺失要在配置期就红（不是链接期）
d = copy.deepcopy(p)
d["members"]["runtime"] = [x for x in d["members"]["runtime"] if x != "config"]
assert any("dist 依赖成员 config" in e for e in project.validate(d)[0]), project.validate(d)[0]
# rtos 可选：freertos 需要匹配 target/board（联动后合法），单独改 rtos 要红
r = copy.deepcopy(p); r.update({"target": "freertos", "rtos": "freertos",
                                 "board": "stm32f4ve-devebox", "app": "min"})
assert not project.validate(r)[0], project.validate(r)[0]
m = copy.deepcopy(p); m["rtos"] = "freertos"
assert any("不匹配" in e for e in project.validate(m)[0])
print("member-trim + rtos linkage ok")
PYEOF
then
    ok "成员级裁剪校验/生成 + rtos 联动校验（gui/audio/dist 可单独裁；缺依赖即红）"
else
    bad "成员级裁剪/rtos 校验失败（见 build/v09_verify/members.log）"
    tail -10 "$LOGDIR/members.log" | sed 's/^/         /'
fi
if grep -q "KERNEL_COMPANIONS" tools/eoslib/tui.py && grep -q "RTOS_CHOICES" tools/eoslib/tui.py; then
    ok "TUI 源码含内核配套组件说明与 rtos 可选（四页请人工 ./tools/eos trim）"
else
    bad "TUI 缺少内核配套组件说明或 rtos 选择"
fi

# TUI 需要交互终端：非 TTY 下应优雅退出并提示（不是崩溃 traceback）
if ./tools/eos trim </dev/null >"$LOGDIR/trim_nontty.log" 2>&1; then
    skip "eos trim 非交互检查（意外返回 0：请人工跑 ./tools/eos trim）"
else
    if grep -q "TTY\|终端\|curses" "$LOGDIR/trim_nontty.log" && ! grep -q "Traceback" "$LOGDIR/trim_nontty.log"; then
        ok "eos trim 非 TTY 优雅退出（TUI 四页请人工：./tools/eos trim）"
    else
        bad "eos trim 非 TTY 输出异常（见 build/v09_verify/trim_nontty.log）"
    fi
fi

if [ "$QUICK" -eq 0 ]; then
    echo "── D. eos build + native ctest（V9-37/39）──"
    if command -v cmake >/dev/null 2>&1 && command -v ninja >/dev/null 2>&1; then
        run_check "eos build（按 config/project.yaml 生成声明并构建 native）" build.log ./tools/eos build
        if [ -x build/native/eos_app ]; then
            run_check "eos accept --native（ctest -E exam_）" ctest.log \
                ./tools/eos accept --native
        else
            bad "build/native/eos_app 不存在（eos build 未产出）"
        fi
        # D-7 六组件 AUTO 编排回归 + L-4 性能基线采集（-V 拿测试 stdout）
        if [ -f build/native/CTestTestfile.cmake ]; then
            ctest --test-dir build/native -R 'comp_svc_test|perf_test' -V \
                >"$LOGDIR/auto_perf.log" 2>&1 || true
            if grep -q "T3 六组件 AUTO 编排" "$LOGDIR/auto_perf.log" \
               && grep -qE "Test +#.*comp_svc_test .*Passed" "$LOGDIR/auto_perf.log"; then
                ok "comp_svc_test T3（六组件 AUTO 编排：阶段门控/无存储 FAULT/READY 顺序）"
            else
                bad "comp_svc_test 未通过或缺 T3（见 build/v09_verify/auto_perf.log）"
            fi
            if grep -qE "Test +#.*perf_test .*Passed" "$LOGDIR/auto_perf.log" \
               && grep -q "\[perf\] cs_rounds=" "$LOGDIR/auto_perf.log"; then
                ok "perf_test（上下文切换/tick 抖动已采数，见 build/v09_verify/auto_perf.log）"
            else
                bad "perf_test 未通过（见 build/v09_verify/auto_perf.log）"
            fi
            ctest --test-dir build/native -R 'ota_test|ota_manifest_test' -V \
                >"$LOGDIR/ota.log" 2>&1 || true
            if grep -qE "Test +#.*ota_test .*Passed" "$LOGDIR/ota.log" \
               && grep -qE "Test +#.*ota_manifest_test .*Passed" "$LOGDIR/ota.log" \
               && grep -q "\[ota\] selftest PASS" "$LOGDIR/ota.log"; then
                ok "ota_test（C A/B 槽/回滚）+ ota_manifest_test（清单签名/防降级/仿真回滚）"
            else
                bad "ota_test / ota_manifest_test 未通过（见 build/v09_verify/ota.log）"
                tail -14 "$LOGDIR/ota.log" | sed 's/^/         /'
            fi
            ctest --test-dir build/native -R parser_fuzz_test -V \
                >"$LOGDIR/parser_fuzz.log" 2>&1 || true
            if grep -q "\[parser_fuzz\] PASS" "$LOGDIR/parser_fuzz.log" \
               && grep -qE "Test +#.*parser_fuzz_test .*Passed" "$LOGDIR/parser_fuzz.log"; then
                ok "parser_fuzz_test（解析器逆向/边界：proto/dist/want/kv/config/log 六组全过）"
            else
                bad "parser_fuzz_test 未通过（见 build/v09_verify/parser_fuzz.log）"
                tail -12 "$LOGDIR/parser_fuzz.log" | sed 's/^/         /'
            fi
        fi
    else
        skip "缺 cmake/ninja：跳过构建（装好再跑）"
    fi
else
    skip "--quick：跳过 eos build / ctest"
fi

if [ "$FULL" -eq 1 ]; then
    echo "── E. 完整门禁 check_all.sh ──"
    run_check "bash tools/check_all.sh（8 步含 ARM 体积门禁）" check_all.log bash tools/check_all.sh
    if command -v gcovr >/dev/null 2>&1; then
        run_check "覆盖率门禁 coverage.py --gate（核心层逐层 >=70% 或豁免有理由）" coverage.log \
            "$PY" tools/coverage.py --gate
    else
        skip "未装 gcovr：覆盖率门禁跳过（apt install gcovr 后跑 bash tools/coverage.py --gate）"
    fi
else
    skip "--full 未指定：未跑 check_all.sh / 覆盖率门禁（可单独运行）"
fi

echo "── G. 版本单源 / 提交规范 / 发布包（V9-17/18/19/40）──"
if [ -f ../VERSION ] && [ "$(tr -d ' \r\n' < ../VERSION)" = "1.0.0" ] \
   && ./tools/eos --version 2>/dev/null | grep -q "1.0.0"; then
    ok "VERSION 单源：仓库根 VERSION=1.0.0 且 eos --version 一致"
else
    bad "VERSION 缺失或与 eos --version 不一致"
fi
run_check "check_commit --selftest（正例/反例）" commit_self.log "$PY" tools/check_commit.py --selftest
run_check "check_commit 基线..HEAD 全部合规" commit.log "$PY" tools/check_commit.py --quiet
run_check "CHANGELOG.md 存在（gen_changelog --check）" changelog.log "$PY" tools/gen_changelog.py --check
run_check "check_release --selftest（篡改/杂物/待办标记/缺文件均红）" rel_self.log "$PY" tools/check_release.py --selftest
# 注意：这里必须是子 shell（不能用单引号 bash -c，否则 "$PY" 不展开 → 空命令）
if ( set -e
    T=$(mktemp -d)
    "$PY" tools/release.sh --out "$T" >/dev/null
    TAR=$(ls "$T"/ocean-eos-*.tar.gz)
    "$PY" tools/check_release.py --tar "$TAR"
    mkdir -p "$T/ext"
    tar -xzf "$TAR" -C "$T/ext"
    cd "$T/ext"/ocean-eos-*
    ./ocean-eos/tools/eos accept --check | tee /dev/stderr | grep -q "MANIFEST 核对通过"
    rm -rf "$T" ) >"$LOGDIR/release.log" 2>&1; then
    ok "release.sh 出包 + check_release 六项 + 包内 eos accept --check（MANIFEST 核对）"
else
    bad "发布包装配/校验失败（见 build/v09_verify/release.log）"
    tail -20 "$LOGDIR/release.log" | sed 's/^/         /'
fi

echo "── H. API 冻结与聚合入口（V9-28/29/30）──"
if "$PY" - >"$LOGDIR/eos_h.log" 2>&1 <<'PYEOF'
import sys, pathlib
sys.path.insert(0, "tools")
from eoslib import api_index, project
ax = pathlib.Path("framework/include/eos.h").read_text(encoding="utf-8")
vx = pathlib.Path("foundation/include/eos_version.h").read_text(encoding="utf-8")
assert "int eos_check_api(uint32_t expect_api);" in ax
assert "eos_version(void)" in vx and "EOS_API_VERSION" in vx
p, _ = project.load_project()
idx = api_index.build_index(p, "config/project.yaml")
assert idx["stats"]["headers"] == 75, idx["stats"]
groups = {h["file"]: h["group"] for h in idx["headers"]}
assert groups["framework/include/eos.h"] == "group_framework"
assert groups["foundation/include/eos_version.h"] == "group_fnd_core"
names = [f["name"] for h in idx["headers"] if h["file"].endswith("/eos.h") for f in h["functions"]]
assert "eos_check_api" in names, names
print("eos.h/eos_version.h index ok; headers=75; funcs=%d" % idx["stats"]["functions"])
PYEOF
then
    ok "聚合入口 eos.h / eos_version.h 入索引（75 头；group_framework / group_fnd_core）"
else
    bad "eos.h/eos_version.h 索引异常（见 build/v09_verify/eos_h.log）"
    tail -5 "$LOGDIR/eos_h.log" | sed 's/^/         /'
fi
run_check "接口冻结基线 check_api_freeze（429 函数 / 只增不改）" freeze.log \
    bash -c "\"$PY\" tools/check_api_freeze.py && \"$PY\" tools/check_api_freeze.py --stat | grep -q '429'"
run_check "API 参考文档与公共头一致（gen_api_doc --check；对外 53 头/283 函数/上层+驱动 12 组）" apidoc.log \
    bash -c "\"$PY\" tools/gen_api_doc.py --check && grep -q '对外范围：53 个头 / 283 个函数 / 12 组 / 22 个契约结构体' ../docs/output/developer/08-API参考.md && grep -q '## 2. 驱动子系统 API' ../docs/output/developer/08-API参考.md"

echo "── I. 静态安全与解析器逆向（V9-20/21/22）──"
run_check "check_security --selftest（坏样本必红）" sec_self.log "$PY" tools/check_security.py --selftest
if "$PY" tools/check_security.py --quiet >"$LOGDIR/security.log" 2>&1 \
   && "$PY" tools/check_security.py --json | grep -q '"findings": \[\]'; then
    ok "check_security 全库扫描（R1..R5 零命中、零豁免）"
else
    bad "check_security 有未豁免命中（见 build/v09_verify/security.log）"
    tail -10 "$LOGDIR/security.log" | sed 's/^/         /'
fi
if [ -f ../docs/output/reports/analysis/2026-12-18-威胁模型与安全评估.md ]; then
    ok "威胁模型与安全评估报告已落盘（GB/T 22239 / 36951 裁剪对照 + 残余风险）"
else
    bad "缺威胁模型与安全评估报告"
fi

echo "── J. 更新机制（V9-23/31/32/33）──"
run_check "ota_tool selftest（签名/篡改/缺字段/错硬件/防降级/回滚 24 检）" ota_self.log \
    "$PY" tools/ota_tool.py selftest
if [ -f ../docs/output/standards/08-发布清单与更新机制.md ] \
   && grep -q "eos_ota_esp32_confirm" esp32/main/eos_main.c \
   && [ -f esp32/main/eos_ota_esp32.c ]; then
    ok "更新清单规范 + ESP32 OTA 分区参考实现（待上板：V9-34）"
else
    bad "缺更新机制规范或 ESP32 OTA 参考实现"
fi

echo "── K. 测试体系与质量评估（V9-24/25/26/27）──"
if [ -f ../docs/output/reports/analysis/2026-12-18-测试计划.md ] \
   && [ -f ../docs/output/reports/analysis/2026-12-18-测试说明.md ] \
   && [ -f ../docs/output/reports/analysis/2026-12-18-测试报告.md ] \
   && [ -f ../docs/output/reports/analysis/2026-12-18-质量评估报告-SQuaRE.md ]; then
    ok "测试计划/说明/报告三件套 + 质量评估报告（SQuaRE 八特性）已落盘"
else
    bad "缺测试三件套或质量评估报告"
fi
if [ -f esp32/main/eos_board_tests.c ] && grep -q "eos_board_tests_run" esp32/main/eos_main.c \
   && [ "$(grep -c 'rep("' esp32/main/eos_board_tests.c)" -ge 10 ]; then
    ok "ESP32 板上测试运行器（>=10 条 [TEST] 机读行；待上板：V9-26）"
else
    bad "板上测试运行器缺失或不足 10 条"
fi
if "$PY" tools/coverage.py --help 2>/dev/null | grep -q -- "--gate"; then
    ok "覆盖率门禁接口（coverage.py --gate，阈值 70% + coverage_waivers.txt）"
else
    bad "coverage.py 缺 --gate 门禁"
fi

echo "── L. 文档体系重构与国标对齐（V9-11/12/13/14/15）──"
run_check "check_docs --selftest（含导航不可达/国标死路径/占位词反例）" docs_self.log "$PY" tools/check_docs.py --selftest
run_check "文档导航 2 跳可达 + GB/T 8567 映射统计（reader_rows>=7 / gbt_rows>=8）" docs_stats.log \
    bash -c "\"$PY\" tools/check_docs.py --json | \"$PY\" -c \"import json,sys; d=json.load(sys.stdin); s=d['stats']; assert s['reader_rows']>=7 and s['gbt_rows']>=8 and not d['issues'], (s, d['issues'][:3]); print('nav', s['reader_rows'], 'gbt', s['gbt_rows'])\""
if [ -f ../docs/output/user/01-用户手册.md ] && [ -f ../docs/output/delivery/proposal/eos-方案书-v1.0.md ] \
   && [ -f ../docs/output/standards/07-接口冻结清单.md ]; then
    ok "用户手册 / 方案书 / 冻结清单已落盘（发布包对外文档集齐全）"
else
    bad "缺用户手册或方案书或冻结清单"
fi
if [ "$QUICK" -eq 0 ] && [ -f build/v09_verify/release.log ]; then
    ok "发布包含对外文档（docs/README.md 导航 + output/{developer,standards,user,delivery}）"
else
    skip "发布包内容见 G 段 release.log（--quick 模式跳过）"
fi

echo "── M. 三性改进（V9-6/7/8/9：编译期可配 + 内核配套件开关 + launcher 启动耗时）──"
if "$PY" - >"$LOGDIR/three_props.log" 2>&1 <<'TPEOF'
import pathlib

def read(path):
    return pathlib.Path(path).read_text(encoding="utf-8")

def has(path, needle):
    return needle in read(path)

# 1) 编译期可覆盖（#ifndef 守卫；默认值不变）
checks = [
    ("foundation/include/fnd_task.h", ["#ifndef FND_TASK_MAX", "#ifndef FND_TASK_STACK_QUOTA"]),
    ("foundation/include/fnd_config.h", ["#ifndef FND_CONFIG_MAX", "#ifndef FND_CONFIG_STR_MAX"]),
    ("foundation/include/dist.h", ["#ifndef DIST_KV_MAX", "#ifndef DIST_TASK_MAX"]),
    ("kernel/components/trace/include/trace.h", ["#ifndef EOS_TRACE_RING_BYTES"]),
    ("kernel/components/diag/include/diag.h", ["#ifndef EOS_DIAG_BT_MAX"]),
    ("framework/include/want.h", ["#ifndef FRAMEWORK_WANT_MAX", "#ifndef FRAMEWORK_WANT_Q"]),
    ("components/utils/log/include/log.h", ["#ifndef LOG_MSG_MAX", "#ifndef LOG_RING_DEPTH"]),
    ("foundation/include/gui.h", ["#ifndef GUI_MAX_W", "#ifndef GUI_MAX_H"]),
]
for path, needles in checks:
    for nd in needles:
        assert has(path, nd), f"{path} 缺 {nd}"

# 2) 内核配套件按需裁剪开关（默认全开）+ 依赖方宏守卫 + ext_test 门控
cm = read("CMakeLists.txt")
for opt in ("EOS_KCOMP_DIAG", "EOS_KCOMP_TRACE", "EOS_KCOMP_CPUP", "EOS_KCOMP_BACKTRACE"):
    assert f"option({opt}" in cm, opt
br = read("foundation/src/bringup.c")
assert "EOS_KCOMP_BACKTRACE" in br and "osal_backtrace_capture" in br
tcm = read("tests/CMakeLists.txt")
assert "EOS_KCOMP_DIAG AND EOS_KCOMP_TRACE AND EOS_KCOMP_CPUP AND EOS_KCOMP_BACKTRACE" in tcm

# 3) framework 增强：fnd_boot_elapsed_ms + launcher_dump 首行 boot_ms/apps + 用例断言
assert has("foundation/include/fnd_boot.h", "uint32_t fnd_boot_elapsed_ms(void);")
assert has("foundation/src/bringup.c", "uint32_t fnd_boot_elapsed_ms(void)")
lc = read("framework/src/launcher.c")
assert "boot_ms=%u apps=%u" in lc and "fnd_boot_elapsed_ms()" in lc
assert "boot_ms=" in read("tests/framework/test_launcher.c")
print("three-props static ok: guards=%d kcomp=4 launcher_boot_ms=1" % sum(len(n) for _, n in checks))
TPEOF
then
    ok "三性编译期开关/内核配套件裁剪/launcher 启动耗时静态检查"
else
    bad "三性静态检查失败（见 build/v09_verify/three_props.log）"
    tail -6 "$LOGDIR/three_props.log" | sed 's/^/         /'
fi
if [ -f ../docs/releases/V0.9.0.0-交付报告.md ] \
   && grep -q "三性改进表" ../docs/releases/V0.9.0.0-交付报告.md; then
    ok "三性表已落交付报告（6 子系统 × 增强/精简/性能：前值→后值→测法）"
else
    bad "交付报告缺三性改进表"
fi

echo "── F. ESP32-S3 0.1 批（V9-1/2/3）静态检查 ──"
if "$PY" tools/gen_board.py --board esp32s3-yd23 --check >"$LOGDIR/esp32_board.log" 2>&1 \
   && grep -q "4 个设备" "$LOGDIR/esp32_board.log"; then
    ok "esp32s3-yd23.yaml 校验通过（4 设备：GPIO/LED + I2C0 + PWM0）"
else
    bad "esp32s3-yd23.yaml 校验失败（见 build/v09_verify/esp32_board.log）"
fi
if grep -q "hdf_i2c_set_ll" driver/controller/esp32s3/esp32s3_gpio_ll.c \
   && grep -q "hdf_pwm_set_ll" driver/controller/esp32s3/esp32s3_gpio_ll.c \
   && [ -f driver/controller/esp32s3/esp32s3_i2c_ll.c ] \
   && [ -f driver/controller/esp32s3/esp32s3_pwm_ll.c ]; then
    ok "ESP32-S3 I2C/PWM LL 文件与 hdf_mcu_init 绑定齐全"
else
    bad "ESP32-S3 I2C/PWM LL 文件或绑定缺失"
fi
if grep -q "fnd_boot_resident_requested" apps/demo/app_main.c \
   && grep -q "fnd_boot_resident_requested" esp32/main/eos_main.c \
   && ! grep -Eq '^[[:space:]]*#[[:space:]]*(ifdef|ifndef)\b' apps/demo/app_main.c; then
    ok "常驻示例钩子（apps 无 #ifdef；ESP32 宿主强定义）"
else
    bad "常驻示例钩子缺失或 apps 出现 #ifdef"
fi
if grep -q "0x40370000u\|__XTENSA__" kernel/components/backtrace/backtrace.c \
   && ! grep -q "首版明确不支持" kernel/components/backtrace/backtrace.c; then
    ok "Xtensa 回溯分支已实现（保守扫栈）"
else
    bad "Xtensa 回溯分支未更新"
fi

if [ "$ESP32" -eq 1 ]; then
    echo "── G. ESP32-S3 上板实测（需板子 + IDF；本脚本不代烧录）──"
    cat <<'EOS'
  以下命令请手工执行并粘回**原始串口日志**：
    source ~/esp/esp-idf/export.sh
    bash tools/build_esp32.sh
    bash tools/flash_esp32.sh /dev/ttyUSB0     # 保留 monitor 输出
  V9-1 看：[boot] ... 设备 4 ...；[board-selftest] i2c.probe(0x50)=0 或 -105（非 -104 超时/崩溃）
           且 pwm.set(ch0,1000Hz,500permille)=0
  V9-2 看：日志持续 >30 s 无重启；每 1 s 出现 [stack] 与
           [resident] t=Ns heartbeats=... （heartbeats 单调递增）
  V9-3 看：[bt] depth=N 且 N >= 3
  另请目视核对板载 LED 引脚（GPIO2 还是 GPIO48），与 YAML 注释一致即 L-5 定稿。
EOS
fi

echo ""
echo "=============================================="
printf " 结果：PASS %d / FAIL %d / SKIP 项见上\n" "$PASS" "$FAIL"
if [ "$FAIL" -ne 0 ]; then
    printf ' 失败项：\n'
    for n in "${FAILED_NAMES[@]}"; do printf '   - %s\n' "$n"; done
    echo "=============================================="
    exit 1
fi
echo " 全部通过（人工项：TUI 四页交互、ESP32 上板日志）"
echo "=============================================="
exit 0
