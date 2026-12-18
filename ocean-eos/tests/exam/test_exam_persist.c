/*
 * test_exam_persist.c —— 阶段性体检 · 存储掉电一致性（fs + ota）
 *
 * 与 tests/fs/test_fs.c、tests/ota/test_ota.c 的分工：
 *   那两个是**定点**用例（某一个失败点、某一个回滚路径）；
 *   这个是**随机扫**：反复"写 → 随机点注入失败 → 模拟重启 → 校验"，
 *   用几百轮去撞那些定点用例没想到的中间态。
 *
 * 两条不可破的硬不变量：
 *   I1 任何时刻重启后，fs 里的**每个存在的文件**内容必须自洽（没有半写）。
 *   I2 ota 一旦成功写入过镜像，后续任何时刻重启都必须有可启动槽（永不变砖）。
 *
 * 为什么用确定性伪随机（LCG）而不是 rand()：
 *   失败要可复现。种子固定，报告里带上种子，任何人能重放同一串操作。
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fs.h"
#include "ota.h"
#include "driver_framework.h"
#include "hdf_internal.h"

/* ─────────────────────────── 框架 ─────────────────────────── */

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); fflush(stdout); }

static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

/* ─────────────────────────── 夹具 ─────────────────────────── */

static const hdf_device_desc_t g_desc_flash = {
    .path = "/dev/flash0", .driver = "flash", .role = "storage.main",
    .init_level = HDF_INIT_STORAGE,
};

static int prepare_clean(void)
{
    hdf_registry_reset();
    hdf_bus_reset();
    hdf_host_flash_reset();
    hdf_flash_fault_reset();
    fs_reset();
    ota_reset();

    int rc = hdf_driver_register(&hdf_driver_flash);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc_flash)) != HDF_OK) return rc;
    if ((rc = hdf_init()) != HDF_OK) return rc;

    rc = fs_init();
    if (rc == FS_E_CRC) {            /* 全新设备：两页都空 */
        rc = fs_format();
        if (rc != FS_OK) return rc;
    }
    if (rc != FS_OK) return rc;

    rc = ota_init();
    /* 全新设备两槽皆空 → NOSLOT 是正常初始态，组件仍可用 */
    if (rc == OTA_E_NOSLOT) rc = OTA_OK;
    return rc;
}

/*
 * 只重启组件，不清 Flash。
 *
 * 注意**不在这里自动 fs_format()**：那会把"两页皆坏 = 数据全丢"这个真正的事故
 * 掩盖成"空盘可用"。是否允许格式化由调用方按"此前是否提交过数据"判断。
 */
static int reboot_fs(void)
{
    fs_reset();
    return fs_init();
}

static int reboot_ota(void)
{
    ota_reset();
    int rc = ota_init();
    if (rc == OTA_E_NOSLOT) return OTA_OK;
    return rc;
}

/* ─────────────────────────── 确定性随机 ─────────────────────────── */

static uint32_t g_seed;

static uint32_t rnd(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed >> 8;
}

/* ─────────────────────────── fs 记录格式 ───────────────────────────
 * [id u32][ver u32][len u32][sum u32] + payload(由 id/ver 确定性生成)
 * 校验方式：读出后按同样规则重新生成，逐字节比对 —— 半写/错位都会被抓到。
 */

#define REC_HDR 16u

static uint32_t fnv1a(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static void build_record(uint8_t *buf, uint32_t id, uint32_t ver, uint32_t len)
{
    memcpy(buf + 0, &id, 4);
    memcpy(buf + 4, &ver, 4);
    memcpy(buf + 8, &len, 4);
    for (uint32_t i = 0; i < len; i++)
        buf[REC_HDR + i] = (uint8_t)(id * 31u + ver * 7u + i * 3u);
    /* sum 字段必须先清零再参与哈希：
     * 否则 buf[12..15] 是调用方栈上的垃圾，写入时与校验时两次哈希的输入不同，
     * 会随机地判出"内容不自洽"（栈恰好复用时又碰巧通过）。
     * 这个坑真踩过：seed=0xA23FB6AE 第 6 轮误报。 */
    memset(buf + 12, 0, 4);
    uint32_t s = fnv1a(buf, REC_HDR + len);
    memcpy(buf + 12, &s, 4);
}

static int verify_record(const uint8_t *buf, size_t got)
{
    if (got < REC_HDR) return -1;
    uint32_t id, ver, len;
    memcpy(&id,  buf + 0, 4);
    memcpy(&ver, buf + 4, 4);
    memcpy(&len, buf + 8, 4);
    if (len > FS_MAX_FILE_SIZE - REC_HDR) return -1;
    if (got != REC_HDR + len) return -1;

    uint8_t tmp[FS_MAX_FILE_SIZE];
    build_record(tmp, id, ver, len);
    return (memcmp(tmp, buf, got) == 0) ? 0 : -1;
}

static int write_record(const char *name, uint32_t id, uint32_t ver, uint32_t len)
{
    uint8_t buf[FS_MAX_FILE_SIZE];
    build_record(buf, id, ver, len);

    int fd = fs_open(name, FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC);
    if (fd < 0) return fd;
    int rc = fs_write(fd, buf, REC_HDR + len);
    (void)fs_close(fd);
    return rc;
}

/* I1：所有存在的文件都必须自洽 */
static int verify_all(char *why, size_t cap)
{
    for (uint32_t i = 0; ; i++) {
        char name[FS_NAME_MAX + 8];
        uint32_t sz = 0;
        int rc = fs_readdir(i, name, sizeof(name), &sz);
        if (rc == FS_E_NOENT) break;
        if (rc != FS_OK) { snprintf(why, cap, "readdir(%u) rc=%d", i, rc); return -1; }

        int fd = fs_open(name, FS_O_READ);
        if (fd < 0) { snprintf(why, cap, "%s 打不开 rc=%d", name, fd); return -1; }

        uint8_t buf[FS_MAX_FILE_SIZE];
        size_t got = 0;
        rc = fs_read(fd, buf, sz, &got);
        (void)fs_close(fd);

        if (rc != FS_OK || got != sz) {
            snprintf(why, cap, "%s 读取异常 rc=%d got=%lu/%u", name, rc, (unsigned long)got, sz);
            return -1;
        }
        if (verify_record(buf, got) != 0) {
            snprintf(why, cap, "%s 内容不自洽（半写/错位，%lu 字节）", name, (unsigned long)got);
            return -1;
        }
    }
    return 0;
}

/* ═══════════════ I1 fs 随机掉电 ═══════════════ */

#define FS_FILES  3
#define FS_ROUNDS 150

static void exam_fs_powercut(void)
{
    t_begin("I1 fs 随机掉电 150 轮（内容必须自洽）");

    int rc = prepare_clean();
    CHECK(rc == FS_OK, "初始准备失败 rc=%d", rc);

    static const char *names[FS_FILES] = { "cfg", "sensor", "log" };
    uint32_t ver[FS_FILES] = { 0, 0, 0 };
    uint32_t inject = 0, torn = 0, commit_fail = 0;
    int committed = 0;      /* 一旦成功提交过，就不再允许"两页皆坏" */

    for (int r = 0; r < FS_ROUNDS; r++) {
        /* 每轮从干净状态开始：注入器是"下一次/第 n 次"语义，若那一轮
         * 没走到触发点，武装状态会跨轮残留，撞上本该干净的 probe 轮。
         * 这不是被测代码的问题，是用例自身的假设必须显式保证。 */
        hdf_flash_fail_next(0);
        hdf_flash_set_torn(0, 0);

        uint32_t op = rnd() % 10;

        if (op < 7) {                       /* 写某个文件 */
            uint32_t f   = rnd() % FS_FILES;
            uint32_t len = 16u + rnd() % 500u;
            ver[f]++;
            rc = write_record(names[f], f + 1u, ver[f], len);
            CHECK(rc == FS_OK, "第 %d 轮写 %s 失败 rc=%d", r, names[f], rc);
        } else if (op < 9) {                /* 删文件 */
            uint32_t f = rnd() % FS_FILES;
            (void)fs_unlink(names[f]);
            ver[f] = 0;
        }
        /* op == 9：本轮什么也不做 */

        /* 25% 概率在 commit 前注入写/擦失败，模拟掉电发生在提交中途。
         * 两种失败形态各占一半：
         *   整次失败（fail_next）—— 假设驱动是原子的；
         *   截断写（set_torn）   —— 写了一半就断电，真实 NOR 会发生。
         * 只测前者，等于把"驱动原子"这个假设当成事实。
         * 每 25 轮那一轮不注入：那一轮要验证"重启后仍可写"，需要干净的前置。 */
        int probe_round = ((r % 25) == 24);
        if (!probe_round && (rnd() % 4u) == 0u) {
            if ((rnd() & 1u) != 0u) {
                /* 第 1 次写 = 条目区，第 2 次写 = 头部：两种情况都要覆盖 */
                uint32_t nth = 1u + (rnd() % 2u);
                size_t   cut = 1u + (size_t)(rnd() % 40u);
                hdf_flash_set_torn(nth, cut);
                torn++;
            } else {
                int n = 1 + (int)(rnd() % 3u);
                hdf_flash_fail_next(n);
            }
            inject++;
        }

        rc = fs_commit();
        if (rc == FS_OK) {
            committed = 1;
        } else {
            commit_fail++;                  /* 注入下失败是预期行为 */
        }

        /* 模拟重启 */
        rc = reboot_fs();
        if (rc == FS_E_CRC) {
            if (committed) {
                t_fail("第 %d 轮重启后两页皆坏（此前已提交过数据 → 数据丢失，seed=0x%08X）",
                       r, g_seed);
                return;
            }
            rc = fs_format();               /* 从未提交过：空盘格式化属正常 */
        }
        if (rc != FS_OK) {
            t_fail("第 %d 轮重启后无法挂载 rc=%d", r, rc);
            return;
        }

        char why[160];
        if (verify_all(why, sizeof(why)) != 0) {
            t_fail("第 %d 轮重启后不变量 I1 被破坏：%s（seed=0x%08X）", r, why, g_seed);
            return;
        }

        /* 每 25 轮验证一次"重启后仍可写"（不能只是只读可用） */
        if (probe_round) {
            ver[0]++;
            rc = write_record(names[0], 1u, ver[0], 64);
            CHECK(rc == FS_OK, "第 %d 轮重启后写入失败 rc=%d", r, rc);
            CHECK(fs_commit() == FS_OK, "第 %d 轮重启后 commit 失败", r);
            committed = 1;
        }
    }

    printf("  [I1] %d 轮：注入 %u 次（其中截断写 %u 次），commit 失败 %u 次（其余成功）\n",
           FS_ROUNDS, (unsigned)inject, (unsigned)torn, (unsigned)commit_fail);
    /* ASCII 标记：exam.sh --selftest 靠它断言"截断写注入真的生效"，不依赖中文编码 */
    printf("  [I1] torn_writes=%u\n", (unsigned)torn);
    t_pass();
}

/* ═══════════════ I2 ota 随机掉电（永不变砖） ═══════════════ */

#define OTA_ROUNDS 60

static uint8_t g_img[OTA_MAX_IMAGE];
static uint8_t g_last[OTA_MAX_IMAGE];
static uint32_t g_last_len, g_last_ver;
static int      g_have_image;

static uint32_t img_byte(uint32_t ver, uint32_t i)
{
    return (uint8_t)(ver * 13u + i * 7u);
}

static void exam_ota_powercut(void)
{
    t_begin("I2 ota 随机掉电 60 轮（永不变砖）");

    int rc = prepare_clean();
    CHECK(rc == OTA_OK, "初始准备失败 rc=%d", rc);

    g_have_image = 0;
    g_last_len = g_last_ver = 0;
    uint32_t ver = 0, inject = 0, finish_fail = 0, ok_rounds = 0;

    for (int r = 0; r < OTA_ROUNDS; r++) {
        ver++;
        uint32_t size = 256u + rnd() % 1500u;
        for (uint32_t i = 0; i < size; i++) g_img[i] = (uint8_t)img_byte(ver, i);

        rc = ota_begin(ver, size);
        if (rc != OTA_OK) { t_fail("第 %d 轮 begin 失败 rc=%d", r, rc); return; }

        int io_bad = 0;
        for (uint32_t off = 0; off < size; off += 64u) {
            uint32_t n = (size - off < 64u) ? (size - off) : 64u;
            if ((rnd() % 10u) == 0u) {          /* 10% 概率写中途失败 */
                hdf_flash_fail_next(1);
                inject++;
            }
            rc = ota_write(g_img + off, n);
            if (rc != OTA_OK) { io_bad = 1; break; }   /* 写失败 = 掉电中断 */
        }

        if (!io_bad) {
            if ((rnd() % 6u) == 0u) {           /* finish 前也可能失败 */
                hdf_flash_fail_next(1);
                inject++;
            }
            rc = ota_finish();
            if (rc == OTA_OK) {
                ok_rounds++;
                memcpy(g_last, g_img, size);
                g_last_len = size;
                g_last_ver = ver;
                g_have_image = 1;
            } else {
                finish_fail++;
            }
        }

        /* 模拟重启 */
        rc = reboot_ota();
        if (rc != OTA_OK) { t_fail("第 %d 轮重启后 ota_init 失败 rc=%d", r, rc); return; }

        int boot = ota_boot();
        if (g_have_image) {
            if (boot != OTA_BOOT_ACTIVE && boot != OTA_BOOT_TRIAL && boot != OTA_BOOT_ROLLBACK) {
                t_fail("第 %d 轮变砖：boot=%d（此前已有可启动镜像，seed=0x%08X）",
                       r, boot, g_seed);
                return;
            }
        } else if (boot == OTA_E_NOSLOT) {
            /* 还没成功写入过任何镜像 —— 允许 */
        }

        if (boot == OTA_BOOT_TRIAL) {
            rc = ota_confirm();
            CHECK(rc == OTA_OK, "第 %d 轮 confirm 失败 rc=%d", r, rc);
        }

        /* 活动镜像必须能读回，且长度合法 */
        uint32_t asz = ota_image_size();
        if (g_have_image && boot >= 0) {
            if (asz > OTA_MAX_IMAGE) { t_fail("第 %d 轮 image_size=%u 越界", r, asz); return; }
            if (asz > 0) {
                uint8_t tmp[OTA_MAX_IMAGE];
                rc = ota_read(tmp, asz, 0);
                if (rc != OTA_OK) { t_fail("第 %d 轮读回镜像失败 rc=%d", r, rc); return; }
                /* 读回的内容必须是"某个完整版本"，不能是半写：由 finish 的 CRC 保证 */
                if (ota_version() == g_last_ver && asz == g_last_len &&
                    memcmp(tmp, g_last, asz) != 0) {
                    t_fail("第 %d 轮读回内容与最后一次成功镜像不一致（seed=0x%08X）", r, g_seed);
                    return;
                }
            }
        }
    }

    printf("  [I2] %d 轮：成功 %u，finish 失败 %u，注入 %u 次；最终版本 %u（槽 %d）\n",
           OTA_ROUNDS, (unsigned)ok_rounds, (unsigned)finish_fail, (unsigned)inject,
           (unsigned)ota_version(), (int)ota_active_slot());
    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(int argc, char **argv)
{
    g_seed = (argc > 1) ? (uint32_t)strtoul(argv[1], NULL, 0) : 0x20261119u;

    printf("=== 阶段性体检 · 存储掉电一致性 ===\n");
    printf("seed=0x%08X（失败可重放：%s 0x%08X）\n\n", g_seed, argv[0], g_seed);

    exam_fs_powercut();
    exam_ota_powercut();

    printf("\n─────────────────────────────\n");
    printf("EXAM PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
