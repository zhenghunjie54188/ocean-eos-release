#!/usr/bin/env bash
# check_all.sh —— 本地门禁（V0.1 起 6 步，V0.3 W3 起 8 步）
#
# 设计意图（见 07-构建-选配与CI.md §7.8）：
#   超过硬指标，开发者就会用 --no-verify 绕过，所有检查形同虚设。
#   V0.0.0.0 的 30 s 指标在加上 ASan 与 Doxygen 后放宽到 60 s（立项报告 D1），
#   V0.2 再放宽到 120 s（D-V2-6），V0.3 新增 min 组合 + size_gate 两步仍不许再放。
#
# 用法：
#   bash tools/check_all.sh                # 完整门禁（0 前置 + 8 步）
#   bash tools/check_all.sh --quick        # 只跑静态检查（1–2 步）
#   bash tools/check_all.sh --with-zephyr  # 8 步之后再跑第三宿主（不计入 120 s 预算）
#
# --with-zephyr 独立于 8 步：它依赖 Zephyr 源码树 + venv（~/zephyrproject），
# 而门禁要能在只有 gcc/cmake 的机器上跑通。所以默认不跑，显式要求才跑，
# 且计时单独计算（D-V2-6 的 120 s 只约束 8 步）。
#
# 缺工具时的行为（重要）：
#   doxygen 未安装 → 打印"跳过"并继续，**不静默通过**，也不假装 0 warning。
#   ASan 只要 gcc 支持就一定能跑（无需额外软件），所以它不设跳过分支。
#   size_gate（第 8 步）缺 arm-none-eabi-size 或缺 ARM ELF → **FAIL，不 SKIP**：
#   软上限的 96 KB 一旦可以"跳过"，就又回到 V0.2 那种"护栏不存在"的状态。

set -euo pipefail

cd "$(dirname "$0")/.."

QUICK=0
WITH_ZEPHYR=0
for _a in "$@"; do
    case "$_a" in
        --quick)       QUICK=1 ;;
        --with-zephyr) WITH_ZEPHYR=1 ;;
        -h|--help)     sed -n '2,15p' "$0"; exit 0 ;;
        *)             echo "未知参数：$_a（可用：--quick | --with-zephyr）" >&2; exit 2 ;;
    esac
done

START=$(date +%s)
PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python

# 60 → 120 s：依据 V0.2 立项报告 D-V2-6。三宿主 + 组件测试 + lwIP 的 48 个源文件
# 在 native 与 ASan 两个 preset 各编一遍，实测 104 s。D-V2-6 明确"到 120 s 必须
# 优化，不许再放"——真到了 120 s 附近就该上 ccache 或拆 preset，而不是再调这个数。
# V0.3 又加了 min 组合（第 7 步）与 size_gate（第 8 步，毫秒级），若逼近上限按 D-V2-6 上 ccache。
BUDGET=120
fail() { echo ""; echo "❌ $1"; exit 1; }

# ── 0（前置）：先确认跑的不是旧代码 ──
# 这一条是被真实事故加上的：V0.4 验证时 `git pull` 失败但没人注意，
# 结果在 V0.3 代码上跑完整套门禁，得出"全绿"的无效结论，白跑 200 s。
# 不计入 8 步编号，也不计入 120 s 预算（它只读文件 + 一次 python，秒级）。
echo "== 0/8 代码版本（前置）=="
if [ -f tools/verify_sync.sh ]; then
    VS_LOG=$(mktemp)
    VS_RC=0
    # || VS_RC=$? 是必须的：set -e 下直接跑会让脚本静默终止，看不到原因
    bash tools/verify_sync.sh --no-net > "$VS_LOG" 2>&1 || VS_RC=$?
    sed 's/^/   /' "$VS_LOG"
    rm -f "$VS_LOG"
    [ "$VS_RC" -eq 0 ] || fail "当前工作区不是 V0.4 完整版本（见上面的 [FAIL] 行）——先同步，再跑门禁"
else
    echo "   跳过（无 verify_sync.sh）"
fi

echo "== 1/8 静态契约检查（分层依赖 + KAL 契约 + HDI 一致性 + 逻辑自检）=="
"$PY" tools/check_deps.py || fail "分层依赖检查未通过（越层 include）"

# 1f：HDI 一致性（V0.6 / V6-5）。纯静态、毫秒级，放在同一"步"里。
# 拦的是"错误码局部定义 / 缺标注 / ABI 不配对 / hw 泄漏进 HDI"。
if [ -f tools/check_hdi.py ]; then
    "$PY" tools/check_hdi.py || fail "HDI 契约不一致（见上）"
else
    echo "   跳过（无 check_hdi.py）"
fi

# 1g：文档路径扫描（V0.6 / 门禁14）。02/03 里出现代码中不存在的路径即拦。
if [ -f tools/check_docs.py ]; then
    "$PY" tools/check_docs.py --selftest --quiet >/dev/null \
        || fail "文档门禁自检失败（见上）"
    "$PY" tools/check_docs.py || fail "文档体系一致性检查未通过（见上）"
else
    echo "   跳过（无 check_docs.py）"
fi

# 1h：KAL 四列对照表齐全（V6-1）。62 个声明每个都要有 @pre/@post/@isr ——
# 03 §3.11 的表就是从这里机械生成的，注释缺了表就会缺列，所以拦在源头。
if [ -f tools/gen_kal_table.py ]; then
    "$PY" tools/gen_kal_table.py --check || fail "KAL 声明缺 @pre/@post/@isr 标注（见上）"
else
    echo "   跳过（无 gen_kal_table.py）"
fi

# 1h 续：arch 四 ISA 符号齐平（V6-3 的"头文件比对"那半）。纯静态、毫秒级，
# 并入同一"步"而不新开步骤编号 —— 理由同下面 1b 的注释：步骤号在历史文档里被引用。
if [ -f tools/check_arch_parity.py ]; then
    "$PY" tools/check_arch_parity.py || fail "arch 各 ISA 符号不齐平（换架构会编不过）"
else
    echo "   跳过（无 check_arch_parity.py）"
fi

# 1n：业务框架层 C API 契约（V0.8 / V8-1）+ 标准 C 公共头（V8-25）。
# 纯静态、毫秒级，并入同一"步"。
if [ -f tools/check_api.py ]; then
    "$PY" tools/check_api.py --quiet || fail "业务框架层 API 契约缺失（见上）"
fi
if [ -f tools/check_c99.py ]; then
    "$PY" tools/check_c99.py --quiet || fail "公共头 -std=c99 -pedantic 不通过（见上）"
fi

# 1o：临界区最长路径审计（V0.8 收尾 / D-13）。纯静态、毫秒级。
# 拦两类：临界区内阻塞/打印/延时/建线程调用（C9），以及单块跨度超阈值。
if [ -f tools/check_crit.py ]; then
    "$PY" tools/check_crit.py --quiet || fail "临界区审计未通过（见上）"
fi

# 1p：开源合规与许可证（V9-42）。纯静态、毫秒级：
# 根 LICENSE/NOTICE/THIRD_PARTY.md 齐全、随包第三方许可白名单、GPL/AGPL 文本 0 命中。
if [ -f tools/check_license.py ]; then
    "$PY" tools/check_license.py --quiet || fail "开源合规门禁未通过（见上）"
fi

# 1s：静态安全门禁（V9-20，立项 §6.2）。R1 危险 API / R2 格式串常量 / R3 密钥 /
# R4 公共头输出缓冲必须带长度 / R5 复用 check_crit（临界区）。豁免见 tools/security_allowlist.txt。
if [ -f tools/check_security.py ]; then
    "$PY" tools/check_security.py --quiet || fail "静态安全门禁未通过（见上）"
fi

# 1q：提交信息规范（V9-17）。只查基线（tools/commit_baseline.txt）之后的提交；
# 非 git 目录 / 浅克隆自动跳过并说明，不算通过也不误红。
if [ -f tools/check_commit.py ]; then
    "$PY" tools/check_commit.py --quiet || fail "提交信息不合规（见上；规范 docs/output/standards/05-Git提交规范.md）"
fi

# 1b：KAL 契约 vs 各 RTOS 实现的覆盖比对（D-V5-17）。纯静态、毫秒级，
# 放在同一"步"里而不是新开第 9 步 —— 8 步结构是 V0.5 §7 写死的，
# 加步骤会让历史文档里的"第 N 步"全部错位。
if [ -f tools/check_kal_abi.py ]; then
    "$PY" tools/check_kal_abi.py --quiet || fail "KAL 契约与某份实现不一致（上板会链接失败）"
else
    echo "   跳过（无 check_kal_abi.py）"
fi

# 1e：脚本可执行位。漏一个就出现"有的能 ./，有的不能"——
# VM 上 `./tools/size_diff.sh` 就是这么被 Permission denied 拒掉的，
# 而它当时正是唯一能给出 184 B 归因的工具。零成本检查，别省。
BADX=""
for f in tools/*.sh; do [ -x "$f" ] || BADX="$BADX $f"; done
if [ -n "$BADX" ]; then
    echo "   缺可执行位：$BADX"
    echo "   修：git update-index --chmod=+x <file>"
    fail "有脚本没有可执行位（用 bash 调也行，但风格要统一）"
else
    echo "   tools/*.sh 全部带可执行位"
fi

# 1d：契约只能加不能减。拆分/改名时漏掉一个声明，编译期不会报（没人调用就查不出来），
# 下游才会以"未定义符号"炸出来 —— 而那时已经没人记得是拆分时丢的。
if [ -f tools/check_api_parity.py ]; then
    "$PY" tools/check_api_parity.py --quiet || fail "公开契约里有静默丢失的符号（见上）"
else
    echo "   跳过（无 check_api_parity.py）"
fi

# 1i：子系统清单一致性（V0.7 / V7-2）。四件事一起查：
#   ID 登记恰好一次、数值落在所属集的段内、foundation/src 每个 .c 都有归属、
#   实现文件不得无条件 include 别集的私有头（D2）。
# 为什么必须进 check_all：V0.7 立了 check_substems.py，但它只在手工跑 ——
# 不进总入口的门禁等于不存在，清单腐化照样能一路合入。
if [ -f tools/check_substems.py ]; then
    "$PY" tools/check_substems.py --quiet || fail "子系统清单与代码不一致（见上）"
else
    echo "   跳过（无 check_substems.py）"
fi

# 1j：SAMGR 依赖图（V0.7 §12「deps 环只有运行期兜底」的补强）。
# 查四件事：ID 表自洽（唯一 + 段位）、deps 引用已定义、无环、stage 单调。
# 为什么放这里而不是留给运行期：环和 stage 排反都是纯静态错误，运行期表现出来
# 只是"启动到第 8 层就 FAULT"或"某服务永久 REGISTERED"，看不出根因。
#
# mkdir 必须在重定向之前：本步在 1c（第 184 行才建 build/）之前跑，
# fresh clone 上 build/ 不存在，`>build/xxx.log` 会失败并因 set -e 直接退出 ——
# 表现成"check_all 什么都没检查就结束了"。与 1c 是同一个坑。
mkdir -p build
# 1n 续（V9-30）：接口冻结基线只增不改 —— 移除公共头函数或改签名即红；新增为 INFO。
# 基线 tools/api_frozen.txt（eos.api.frozen/1），配套 docs/output/standards/07-接口冻结清单.md。
if [ -f tools/check_api_freeze.py ]; then
    "$PY" tools/check_api_freeze.py --quiet || fail "接口冻结基线被破坏（移除/签名变更，见上）"
fi
# 1n 续（V9-30）：API 参考文档与公共头一致（docs/output/developer/08-API参考.md 自动生成）。
if [ -f tools/gen_api_doc.py ]; then
    "$PY" tools/gen_api_doc.py --check || fail "API 参考过期（跑 python3 tools/gen_api_doc.py --write 刷新）"
fi

if [ -f tools/check_samgr_deps.py ]; then
    # 注意：本脚本开着 set -e，所以不能用 `cmd || {...}` 之外的形式接退出码。
    "$PY" tools/check_samgr_deps.py >build/samgr_deps.log 2>&1 \
        || { cat build/samgr_deps.log; fail "SAMGR 依赖图有问题（撞号 / 未定义 / 环 / stage 倒置）"; }
    # grep 不匹配会返回 1 —— 必须放进 if，否则 set -e 会让整个 check_all 静默退出
    if grep -q "当前没有任何服务声明 deps" build/samgr_deps.log; then
        echo "   （注意：当前无 deps 声明，环检测暂无数据 —— 机制已就位，未被数据覆盖）"
    fi
else
    echo "   跳过（无 check_samgr_deps.py）"
fi

# 1k：子系统越权的符号级检查（补 §12「D2 的符号级检查」）。
# include 级干净不代表链接级干净 —— 一句 extern 声明就能绕过 check_substems。
# 需要 ARM 中间产物：没有就返回 2（缺前提），这里降级成"未验"而不是"通过"。
if [ -f tools/check_sym_subsys.py ]; then
    # 这里的退出码是"结论"（0 绿 / 1 红 / 2 缺前提），不是"命令失败"，
    # 所以必须临时关掉 set -e 才能读到它 —— 否则 rc=2 会让脚本直接退出，
    # 表现成"检查没跑，但 check_all 提前结束了"，比不检查更难查。
    set +e
    "$PY" tools/check_sym_subsys.py >build/sym_subsys.log 2>&1
    sym_rc=$?
    set -e
    case $sym_rc in
        0) grep -E "^\[sym\] ✔" build/sym_subsys.log | sed 's/^/   /' || true ;;
        2) echo "   未验（缺 ARM 中间产物，先跑 trim_matrix --stage base）" ;;
        *) cat build/sym_subsys.log; fail "有跨集私有符号引用（见上）" ;;
    esac
else
    echo "   跳过（无 check_sym_subsys.py）"
fi

# 1l：samgr.c 行数上限（决策 3C：2026-12-12 从 400 上调到 500）。
#
# 为什么上限要由脚本守：抬一次上限之后，没有人会记得原本是 400。
# 写在文档里的数字会被下一轮当成"参考"，写在门禁里的数字才会在越线当天变红。
# 超了就该按职责拆分（比如把"按名查找"那一族切出去），而不是第二次抬上限。
SAMGR_MAX_LINES=500
if [ -f foundation/src/samgr.c ]; then
    samgr_n=$(wc -l < foundation/src/samgr.c | tr -d ' \r')
    if [ "${samgr_n:-0}" -gt "$SAMGR_MAX_LINES" ]; then
        fail "samgr.c ${samgr_n} 行 > 上限 ${SAMGR_MAX_LINES} 行 —— 该按职责拆分，不要再抬上限"
    else
        echo "   samgr.c ${samgr_n}/${SAMGR_MAX_LINES} 行"
    fi
fi

# 1m：重复收录（同一个 TU 被编进固件两次）。
# 需要 ELF：这条只有链接之后才有意义，缺产物时降级成"未验"而不是"通过"。
# 为什么放进 check_all：verify_all 的 S3 只在跑完整验收时才看它，
# 而"某个 TU 被编了两遍"属于典型的低级错误，应该在每次提交前的门禁里就拦住。
if [ -f tools/check_dups.py ]; then
    if [ -f build/trim/base/eos_app.elf ]; then
        if "$PY" tools/check_dups.py --elf build/trim/base/eos_app.elf >build/dups.log 2>&1; then
            echo "   无重复收录（$(grep -oE 'DUP_COUNT=[0-9]+' build/dups.log | head -1)）"
        else
            cat build/dups.log
            fail "有重复收录（同一个 TU 被编进固件两次，见上）"
        fi
    else
        echo "   未验（缺 build/trim/base/eos_app.elf，先跑 trim_matrix --stage base）"
    fi
fi

# 1c：无 OS 逻辑自检。ext/utils/support 与配置校验本来就不依赖 OS 实现，
# 用 tests/host_stub 顶上两三个原语即可在任意主机（含 Windows）跑，
# 不必等 ctest（ctest 需要 POSIX 主机或 arm 工具链）。桩不入固件。
if [ -f tools/logic_check.sh ]; then
    # build/ 要到第 3 步才建；这一步在它之前跑，自己先建，否则 fresh clone 上
    # 重定向直接失败，会被误判成"逻辑自检未通过"（假红比不跑更糟）。
    mkdir -p build
    bash tools/logic_check.sh >build/logic.log 2>&1 \
        && echo "   逻辑自检通过（build/logic.log）" \
        || { tail -20 build/logic.log; fail "逻辑层自检未通过（见上）"; }
fi

echo "== 2/8 组件选配校验 =="
if [ -f tools/resolve_components.py ]; then
    "$PY" tools/resolve_components.py --check --board "${BOARD:-host}" \
        || fail "组件选配校验未通过（依赖/能力/角色不匹配）"
else
    echo "   跳过（无 resolve_components.py）"
fi

if [ "$QUICK" -eq 1 ]; then
    END=$(date +%s); echo ""; echo "✅ --quick 通过，用时 $((END-START))s"
    exit 0
fi

echo "== 3/8 native 构建 =="
# 失败时必须把原因打出来。原来这里写 >/dev/null，构建一红就只剩"❌ 编译失败"，
# 还得回来手工重跑一次才能看到是哪个文件哪一行——这个来回白花了不止一次。
mkdir -p build
if ! cmake --preset native >build/configure.log 2>&1; then
    echo "   ↓ 配置失败（完整日志 build/configure.log）"
    tail -30 build/configure.log
    fail "CMake 配置失败（检查 cmake ≥ 3.20、ninja 是否安装）"
fi
if ! cmake --build build/native -j >build/build.log 2>&1; then
    echo "   ↓ 编译错误（完整日志 build/build.log）"
    grep -E "error:|Error [0-9]|ld: " -A3 build/build.log | head -40 || tail -40 build/build.log
    fail "编译失败"
fi

echo "== 4/8 单测 =="
# -E exam_：体检用例（压力/泄漏/随机掉电）由 tools/exam.sh 定期跑，不进提交门禁。
# 不排除的话 exam_osal_stress 单次约 44 s，会在 native/asan/min 三处各跑一遍，
# 光它就吃掉 132 s，120 s 预算必超——这是 V0.3 就存在的口径问题，V0.4.1 修掉。
ctest --test-dir build/native --output-on-failure -E exam_ || fail "单测未通过"

echo "== 5/8 ASan + UBSan（B4/B5：零报告才算过）=="
cmake --preset native-asan >build/configure-asan.log 2>&1 || {
    tail -30 build/configure-asan.log
    fail "native-asan 配置失败"
}
cmake --build build/native-asan -j >build/build-asan.log 2>&1 || {
    grep -E "error:|Error [0-9]|ld: " -A3 build/build-asan.log | head -40 || tail -40 build/build-asan.log
    fail "native-asan 编译失败"
}
ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" \
UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
    ctest --test-dir build/native-asan --output-on-failure -E exam_ \
    || fail "sanitizer 有报告（这是好事：早发现。按严重度分批修）"

echo "== 6/8 Doxygen（D2：0 warning）=="
if command -v doxygen >/dev/null 2>&1; then
    mkdir -p build
    # 用「非致命」配置跑一次，把问题**一次列全**。
    # 直接 WARN_AS_ERROR=YES 会在第一个 error 处 abort —— 于是变成
    # "修一个、跑一次、再撞下一个"，为一个 @isr 白跑了三轮。
    # 列全了再改，一轮能解决；判定口径没变，仍然是 0 条才算过。
    # 输出目录沿用 Doxyfile 里的 build/doxygen，不污染仓库。
    sed 's/^WARN_AS_ERROR.*/WARN_AS_ERROR = NO/' Doxyfile > build/Doxyfile.gate
    doxygen build/Doxyfile.gate > build/doxygen-gate.log 2>&1 || true
    n_warn=$(grep -cE "(warning|error):" build/doxygen-gate.log || true)
    if [ "${n_warn:-0}" -gt 0 ]; then
        echo "   ↓ doxygen 报告（共 ${n_warn} 条，全部列出）"
        grep -E "(warning|error):" build/doxygen-gate.log | head -40
        fail "文档门禁未通过（拦的是『写了但写错』，不是『没写』）"
    fi
    echo "   0 warning"
else
    echo "   跳过：未安装 doxygen（不视为通过——装完再跑，或接受此项未验证）"
fi

echo "== 7/8 min 组合（log + kv，D-V3-3）=="
# 裁剪后必须还能编能跑：证明"裁掉的是可选项，不是隐式依赖"。
# V0.4 W2 起 min 不是缓存开关而是清单文件（config/components-min.yaml），
# 与产品清单共用同一套 resolve 路径——两套真值是 V0.3 的老问题。
# 用独立 build/native-min，不污染主 native 构建目录。
cmake --preset native-min >build/configure-min.log 2>&1 || {
    tail -30 build/configure-min.log
    fail "min 组合配置失败（config/components-min.yaml 下依赖闭包破了）"
}
cmake --build build/native-min -j >build/build-min.log 2>&1 || {
    grep -E "error:|Error [0-9]|ld: |undefined reference" -A3 build/build-min.log | head -40 || tail -40 build/build-min.log
    fail "min 组合编译失败（裁剪暴露了隐藏耦合，R4）"
}
ctest --test-dir build/native-min --output-on-failure -E exam_ || fail "min 组合用例未通过"

echo "== 8/8 体积门禁（ARM ELF 对 96 KB 软上限）=="
# 这是 07 §7.6.1 的护栏落到门禁里的唯一一步。两条铁律（立项报告 §4.3）：
#   1) 缺工具链或缺 ELF → FAIL，不是 SKIP：软上限一旦能"跳过"就等于没有护栏。
#   2) 超 96 KB → FAIL：D-V3-7，登记偏差也不放宽预算。
ARM_ELF=build/freertos/eos_app.elf
if ! command -v arm-none-eabi-size >/dev/null 2>&1; then
    fail "缺 arm-none-eabi-size：软上限无法判定。装 gcc-arm-none-eabi 后重跑，不视为通过"
fi
if [ ! -f "$ARM_ELF" ]; then
    fail "缺 $ARM_ELF：先构建 ARM 目标（cmake --preset freertos && cmake --build build/freertos -j）"
fi
"$PY" tools/size_budget.py --elf "$ARM_ELF" --target freertos --tag gate \
    || fail "RAM/FLASH 超预算（96 KB 软上限 / 128 KB FLASH）——按 07 §7.6.2 裁，不放宽（D-V3-7）"

END=$(date +%s)
ELAPSED=$((END-START))
echo ""
if [ "$ELAPSED" -gt "$BUDGET" ]; then
    echo "⚠️  门禁耗时 ${ELAPSED}s，超过 ${BUDGET}s 硬指标——优化或拆分，不要靠 --no-verify 绕过"
else
    echo "✅ 8 步门禁全部通过，用时 ${ELAPSED}s"
fi

# ── 附加：第三宿主（默认不跑，--with-zephyr 才跑）──
# 单独计时：Zephyr 首次全量构建约 60–90 s，塞进 120 s 预算必然超，
# 这正是 D-V2-6 "不许再调大预算"的边界所在。
if [ "$WITH_ZEPHYR" = "1" ]; then
    ZSTART=$(date +%s)
    echo ""
    echo "== 附加：Zephyr native_sim（第三宿主，不计入 8 步预算）=="
    if ! bash tools/zephyr_build.sh; then
        fail "Zephyr 端口用例未通过（详见上面的 PASS/FAIL 汇总）"
    fi
    echo "   用时 $(( $(date +%s) - ZSTART ))s"
fi

exit 0
