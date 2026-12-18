# proto

帧封装、CRC16/CRC32、流式解析。**纯函数组件**：无全局状态、无动态分配、无线程。

## 提供什么

| 接口 | 用途 |
|---|---|
| `proto_crc16_ccitt(data, len)` | CRC-16/CCITT-FALSE，自检向量 `"123456789" → 0x29B1` |
| `proto_crc32(data, len)` | CRC-32/IEEE 802.3，自检向量 `"123456789" → 0xCBF43926` |
| `proto_frame_encode(f, out, out_len)` | 编码一帧，返回字节数；0 = 失败 |
| `proto_frame_decode(buf, len, out, consumed)` | 流式解析一帧 |

## 帧格式

```
+------+------+--------+--------+---------+--------+
| 0xAA | 0x55 | len_lo | len_hi | payload |  crc   |
+------+------+--------+--------+---------+--------+
                     2 字节小端        len       2 字节小端
```

CRC 只覆盖 `payload`，不覆盖头与长度。理由：头部是常量，长度错了会被长度检查先拦住；把 CRC 放在负载上，能抓出"内容被改写、长度没变"这类最常见的错。

## 解析语义（这部分比算法重要）

`proto_frame_decode` 返回 4 种结果，**每种都要看 `consumed`**：

| 返回 | 含义 | `consumed` |
|---|---|---|
| `PROTO_OK` | 解出一帧 | 整帧长度 |
| `PROTO_E_AGAIN` | 数据不足，或跳过了前导垃圾 | 可丢弃的字节数（可能为 0） |
| `PROTO_E_CRC` | 校验失败 | 2（只跳帧头，保留后面可能的好帧） |
| `PROTO_E_LEN` | 长度字段非法 | 2 |

调用方的标准循环：

```c
size_t off = 0;
while (off < len) {
    size_t used = 0;
    int rc = proto_frame_decode(buf + off, len - off, &f, &used);
    if (rc == PROTO_OK) { handle(&f); off += used; continue; }
    if (used == 0) break;          /* 数据不够，等下一批 */
    off += used;
}
```

## 限制

- 单帧负载上限 `PROTO_FRAME_MAX_PAYLOAD`（默认 64，可在 bundle.json 的 options 里改）
- 不做转义/字节填充：如果链路上可能出现 0xAA 0x55，请在上层加 SLIP/COBS
- 不做多帧聚合与超时重传：那是 `comm_*` 组件的职责

## RAM / Flash

| 项 | 值 |
|---|---|
| 静态 RAM | 0（只有调用方传入的 `proto_frame_t`，默认 66 字节） |
| Flash | 约 1.5 KB（按位 CRC，未用查表） |
| 线程 | 0 |
