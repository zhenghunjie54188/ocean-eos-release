# 05 · Git 提交规范与发布流程

> **文档信息**
> - 类型：规范
> - 状态：现行
> - 适用版本：V1.0+
> - 最后核对：2026-12-18

> 依据：立项报告 [`V0.9.0.0` §5](../../proposals/V0.9.0.0-发布准备与标准化立项报告.md)、
> 判据 V9-17 / V9-18 / V9-19 / V9-40。提交信息门禁 `tools/check_commit.py`；
> 发布包装配 `tools/release.sh`；发布包门禁 `tools/check_release.py`。

## 1. 分支与版本模型（三条线）

| 对象 | 规则 |
|---|---|
| `main` | **稳定主干**：只接收「一版开发完成、验收通过」的 `dev → main` 合并；禁止日常直接提交 |
| `dev` | **开发分支**：日常开发提交全部落这里；允许中间态，但提交信息必须合规（`check_commit.py`） |
| `release/vX.Y` | **发布分支**：版本冻结时从 `main` 切出，只接收修复与回滚；禁止未评审特性并入 |
| 标签 `vX.Y.Z` | 只打在 `release/vX.Y` 上；**仅在项目负责人明确指示发布时由人工创建** |
| 版本单源 | 仓库根 `VERSION`（`MAJOR.MINOR.PATCH`）；构建（`EOS_VERSION_STR`）、启动 banner、`eos --version`、发布包/MANIFEST 都从这里取 |
| 变更记录 | 根 `CHANGELOG.md`（`tools/gen_changelog.py --write` 生成 + 人工审校） |

**发布纪律（当前状态）**：项目仍处于开发状态，**暂不对外发布**；`release/*` 分支与 `vX.Y.Z`
标签在收到明确发布指令前不创建。`tools/release.sh` 允许本地自测出包（`dist/`），但**不打标签、
不推送、不分发**。

## 2. 提交信息规范（`check_commit.py` 强制）

```
<type>(<scope>): <subject>

<body：为什么、影响面；一行一因>

Refs: V9-xx[, V9-yy]
```

| 项 | 规则 |
|---|---|
| `type` | `feat` / `fix` / `perf` / `refactor` / `docs` / `test` / `build` / `ci` / `chore` / `release` |
| `scope` | 必填；小写字母/数字/`-`/`_`（模块、批次或判据代号，如 `trim` `api` `esp32` `d7` `v09`） |
| `subject` | 1–72 字符；不以句号/分号结尾；首尾无空白；标题总长 ≤ 100 |
| 破坏性变更 | 标题写 `type(scope)!: ...` **且**正文必须有 `BREAKING CHANGE: <说明>` footer；两者缺一即红 |
| 追溯 | 正文末尾 `Refs: V9-xx` 指向判据号（有就写，门禁不强制） |
| 豁免 | `Merge ...`、`Revert "..."`、`fixup! ...`、`squash! ...`（工具生成） |
| 一个提交一个意图 | 禁止把无关改动、生成物（`build/`、`dist/`）、`__pycache__` 混入提交 |
| 历史不改写 | 规范自 V0.9 基线提交起强制（`tools/commit_baseline.txt`）；历史提交**不重写** |

```bash
python3 tools/check_commit.py                    # 基线..HEAD 全查
python3 tools/check_commit.py --range A..B       # 指定区间
python3 tools/check_commit.py --message-file .git/COMMIT_EDITMSG   # 单条（可做 commit-msg 钩子）
python3 tools/check_commit.py --selftest         # 规则自检（正例 6 / 反例 9）
```

## 3. 版本与构建输出一致（V9-18）

| 位置 | 来源 | 检查 |
|---|---|---|
| 仓库根 `VERSION` | 人工维护（单源） | `check_release` / `eos accept` 核对一致 |
| CMake `EOS_VERSION_STR` | 读 `../VERSION` 注入 `eos_flags` 与 esp32 `eos` 组件 | `eos_version_string()` 返回该值 |
| 启动 banner | `[boot] 固件 Ocean_eOS V1.0.0（API 1）` | 串口 / native 输出可见 |
| `./tools/eos --version` | `eoslib.version.read_version()` | `ocean-eos 1.0.0 (api 1)` |
| 发布包 `MANIFEST.version` | `release.sh` 取 `VERSION`，不等即拒绝出包 | `check_release.py` / `eos accept --check` |
| 标签名 | `v` + `VERSION`（`eoslib.version.tag()`） | 仅在明确发布指令下人工 `git tag` |

## 4. 发布包（整洁化，V9-19）

```bash
bash tools/release.sh                     # 默认读 VERSION（1.0.0）
bash tools/release.sh 1.0.0 --list        # 只列出入包文件
python3 tools/check_release.py --tar dist/ocean-eos-1.0.0.tar.gz
python3 tools/check_release.py --tar dist/ocean-eos-1.0.0.tar.gz --build   # 干净解包后独立构建 + ctest
```

**入包白名单**

- 根：`VERSION` / `LICENSE` / `NOTICE` / `THIRD_PARTY.md` / `README.md` / `CHANGELOG.md`
- `ocean-eos/**`（源码六层、`framework/`、`apps/`、`tests/`、`tools/`、`board/`、`config/`、
  `cmake/`、`esp32/`、`third_party/`；排除 `build/`、`__pycache__`、`*.pyc`、`esp32/sdkconfig*`）
- `docs/output/{developer,standards,user,delivery}/**` + 生成的 `docs/README.md`（发布包版导航）
- 包根 `MANIFEST`（`eos.manifest/1` JSON：版本、hw、api_abi、commit、全文件 `{name,size,sha256}`）

**不入包**（内部过程材料，仅源码仓）：`docs/research`、`docs/proposals`、`docs/releases`、
`docs/output/reports`、`docs/output/00-输出文档说明.md`、`docs/architecture`、`.git/`、`build/`、`dist/`。

**`check_release.py` 六项**：A 清单逐文件 sha256/size、无未登记文件、版本一致 · B 必需文件 ·
C 无内部目录/版本控制/缓存目录 · D 无待办标记（白名单 `_skeleton` 模板与 `third_party` 原样源码）、
无硬编码绝对路径、无私钥/口令字面量 · E `check_license.py --package` · F 文档相对链接有效
（`proposals/releases/research/reports/architecture` 视为仅源码仓参考）· G `--build` 解包后独立构建 + `ctest -E exam_`。

## 5. 发布验收（使用者视角，V9-40）

全部在发布包解包目录（与开发仓隔离）执行，仅 Ubuntu VM（Windows 端目前不支持）：

```bash
mkdir -p ~/accept && tar -xzf ocean-eos-1.0.0.tar.gz -C ~/accept
cd ~/accept/ocean-eos-1.0.0
sha256sum -c ocean-eos-1.0.0.tar.gz.sha256 2>/dev/null || true   # 包外校验（有 .sha256 文件时）
./ocean-eos/tools/eos accept --check      # MANIFEST/VERSION/配置核对
./ocean-eos/tools/eos trim                # TUI 选配（仅 Ubuntu）
./ocean-eos/tools/eos build               # native 构建（ESP32：target=esp32 走 IDF 脚本）
./ocean-eos/tools/eos accept --native     # ctest -E exam_
./ocean-eos/tools/eos flash --port /dev/ttyUSB0   # ESP32-S3 烧录 + 串口
```

验收前后在开发仓跑 `git status --porcelain`，两次都应为空（隔离证据）。

## 6. 变更记录与文档登记

- 每个批次完成：`gen_changelog.py --write` 刷新 `CHANGELOG.md`（随提交入库）；
- 新交付报告登记 `docs/releases/00-版本报告说明.md`；立项/变更单登记 `docs/proposals/00-管理说明.md`；
- `docs/README.md`（总导航）与根 `README.md` 的入口在新增对外文档时同步。

## 7. 检查点速查

| 什么时候 | 跑什么 | 期望 |
|---|---|---|
| 每次提交前 | `python3 tools/check_commit.py --message-file ...` 或提交后 `check_commit.py` | 0 违规 |
| 每次提交前 | `bash tools/check_all.sh`（或 `verify_v09.sh`） | 全 PASS |
| 出包前 | `python3 tools/release.sh && python3 tools/check_release.py --tar dist/…` | 0 失败 |
| 发布（收到明确指令时） | `git tag vX.Y.Z` on `release/vX.Y` → `check_release --build` → 分发 | 标签 + sha256 + 验收记录 |

## 8. 变更记录

| 版本 | 日期 | 变更 |
|---|---|---|
| V0.9-r1 | 2026-12-18 | 首版：三线分支、提交格式与 `check_commit.py`、`VERSION` 单源、`release.sh`/`check_release.py`、发布包白名单、验收流程 |
