# log

分级日志。唯一硬要求：**不能因为日志把系统卡死，但 ERROR 不能丢**。

## 丢弃策略（D5 定稿）

| 情形 | ERROR | WARN | INFO | DEBUG |
|---|---|---|---|---|
| 队列未满 | 入队 | 入队 | 入队 | 水位 < 75% 才入队 |
| 队列满 | **同步直写**（最多等 2 ms） | 挤掉最旧一条 | 丢弃 + 计数 | 丢弃 + 计数 |
| 拿不到锁（10 ms 超时） | 同步直写 | 丢弃 + 计数 | 丢弃 + 计数 | 丢弃 + 计数 |
| 后端也没接 | 计入 `fatal` | — | — | — |

三个数字决策的理由：

1. **写日志最多阻塞 10 ms** —— 调用者可能是 1 kHz 循环里的代码，不能无限等
2. **ERROR 走同步旁路** —— 队列满时连 ERROR 也丢，等于最关键信息丢失
3. **DEBUG 在 75% 水位就让路** —— 提前留空间给 WARN/ERROR，而不是等满了再抢

## 用法

```c
static int uart_sink(const char *buf, size_t len) { return uart_write(buf, len); }

log_set_sink(uart_sink);
log_init(LOG_LVL_INFO);            /* 起输出线程，栈计入 fnd_task 预算 */

LOG_INFO("net", "connected, rssi=%d", rssi);
LOG_ERROR("fs", "mount failed: %d", rc);
```

## 与文档的偏差

| 项 | 文档 | 实现 | 理由 |
|---|---|---|---|
| 环形缓冲条数 | 512 条 | **32 条** | 512 × 128 B = 64 KB，占本芯片 128 KB SRAM 的一半。32 条约 4.3 KB，可用 `LOG_RING_DEPTH` 调 |

## RAM / Flash

| 项 | 值 |
|---|---|
| 静态 RAM | 约 4.3 KB（32 条 × 128 B）+ 三把锁/信号量 |
| Flash | 约 2.5 KB |
| 线程 | 1（owner = `log`，栈 3 KB，计入 `fnd_task` 统计） |

## 测试

`tests/log/test_log.c`，10 项。用 `log_init_ex(level, 0)` **不启动输出线程**——
丢弃策略必须是确定的，有后台线程就无法断言"到底该丢哪一条"。
线程本身的正确性由 `eos_app` 冒烟覆盖。
