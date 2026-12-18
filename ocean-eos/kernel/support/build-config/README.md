# support/build-config —— 配置生成与校验的唯一入口

对应提案 §4.1 的 `support/build-config/`：**只放入口，不放第二份实现**。

| 脚本 | 作用 | 真实现 |
|---|---|---|
| `config_check.sh` | 校验组件选配闭包 + 板级 YAML + 部件声明 | `tools/resolve_components.py --check`、`tools/gen_board.py` |
| `layout_check.sh` | 校验两子系统的分层规则与 KAL 契约一致性 | `tools/check_deps.py`、`tools/check_kal_abi.py` |

为什么不让脚本自己解析 YAML：一处真值原则（V0.4 D-V4-1 的延续）。
这里多写一行解析，就会出现"构建用的闭包"与"校验用的闭包"两份，
而它们迟早会说不一样的话。
