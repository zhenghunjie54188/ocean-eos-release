/*
 * test_fw_utils.c —— 框架小工具用例（环形缓冲 / 有界字符串）
 *
 * 这类"以后会有人用"的工具最容易悄悄坏：没人调用就没人发现它早就不对了。
 * 所以它们一落地就得有用例，并且能在无 OS 的逻辑自检里跑。
 */

#include <stdio.h>
#include <string.h>

#include "hdf_util.h"

static int g_fail;

#define CHECK(c, m) do {                                                        \
    if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, (m)); g_fail++; } \
} while (0)

typedef struct { uint16_t id; uint16_t pad; uint32_t v; } rec_t;

int main(void)
{
    /* ── 环形缓冲 ── */
    static uint8_t mem[4 * sizeof(rec_t)];
    hdf_ringbuf_t rb;
    CHECK(hdf_rb_init(&rb, mem, sizeof(rec_t), 4) == 0, "init 成功");
    CHECK(hdf_rb_count(&rb) == 0u, "初始为空");
    CHECK(hdf_rb_at(&rb, 0u, &(rec_t){0}) == 0, "空环取不到");

    for (uint32_t i = 0; i < 4u; i++) {
        rec_t r = { (uint16_t)i, 0, i * 10u };
        CHECK(hdf_rb_push(&rb, &r) == 0, "push 不失败");
    }
    CHECK(hdf_rb_count(&rb) == 4u, "装满 4 条");

    rec_t got;
    CHECK(hdf_rb_at(&rb, 0u, &got) == 1 && got.id == 0u && got.v == 0u, "最旧一条是第 0 条");
    CHECK(hdf_rb_at(&rb, 3u, &got) == 1 && got.id == 3u, "最新一条是第 3 条");

    /* 溢出：覆盖最旧，dropped 记账 */
    rec_t extra = { 99u, 0, 990u };
    CHECK(hdf_rb_push(&rb, &extra) == 0, "溢出仍成功");
    CHECK(hdf_rb_count(&rb) == 4u, "容量不变");
    CHECK(hdf_rb_dropped(&rb) == 1u, "丢 1 条（可用于判断漏了多少）");
    CHECK(hdf_rb_at(&rb, 0u, &got) == 1 && got.id == 1u, "最旧变成第 1 条");
    CHECK(hdf_rb_at(&rb, 3u, &got) == 1 && got.id == 99u, "最新是刚 push 的");
    CHECK(hdf_rb_at(&rb, 4u, &got) == 0, "越界取不到");

    hdf_rb_reset(&rb);
    CHECK(hdf_rb_count(&rb) == 0u && hdf_rb_dropped(&rb) == 0u, "reset 清计数");

    /* 非法参数：必须拒，不能崩 */
    CHECK(hdf_rb_init(NULL, mem, 4, 4) != 0, "空句柄必须拒");
    CHECK(hdf_rb_init(&rb, NULL, 4, 4) != 0, "空缓冲必须拒");
    CHECK(hdf_rb_init(&rb, mem, 0, 4) != 0, "0 长度必须拒");
    CHECK(hdf_rb_init(&rb, mem, 4, 1) != 0, "容量 <2 必须拒");

    /* ── 有界字符串 ── */
    char s[8];
    CHECK(hdf_strlcpy(s, "abc", sizeof(s)) == 3u && strcmp(s, "abc") == 0, "普通拷贝");
    CHECK(hdf_strlcpy(s, "0123456789", sizeof(s)) == 7u, "超长返回实际写入长度");
    CHECK(s[7] == '\0', "超长必须 0 结尾");
    CHECK(hdf_strlcpy(s, NULL, sizeof(s)) == 0u && s[0] == '\0', "NULL 源写空串");
    CHECK(hdf_strlcpy(NULL, "x", 8) == 0u, "空目标不崩");
    CHECK(hdf_strlcpy(s, "x", 0u) == 0u, "0 容量不崩");

    if (g_fail == 0) { printf("fw_utils: 全部通过\n"); return 0; }
    printf("fw_utils: %d 项失败\n", g_fail);
    return 1;
}
