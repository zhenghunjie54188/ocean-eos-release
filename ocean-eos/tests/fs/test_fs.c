/*
 * test_fs.c —— 组件 fs 验证（V0.2 / W2）
 *
 * 两层验证：
 *   1. 功能层：open/read/write/seek/close/unlink/readdir 的语义与边界
 *   2. 掉电层：commit 过程中注入写/擦失败，旧页必须仍然完整
 *
 * 掉电用例为什么这么写：
 *   真实掉电无法在单测里复现，但"擦除失败 / 写入失败"是它的等价类——
 *   只要"失败后仍能从旧页挂出旧内容"，就说明没有出现两页都坏的中间态。
 *   注意这里注入的是后端失败，不是"拔电瞬间"的位级损坏；后者只能实测。
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "driver_framework.h"
#include "hdf_internal.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }

static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

/* ─────────────────────────── 准备 ─────────────────────────── */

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

    int rc = hdf_driver_register(&hdf_driver_flash);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc_flash)) != HDF_OK) return rc;
    if ((rc = hdf_init()) != HDF_OK) return rc;
    return fs_init();
}

/* 只重新挂载，不清 Flash（模拟"重启"） */
static int remount(void)
{
    fs_reset();
    return fs_init();
}

static int write_file(const char *name, const void *data, size_t len)
{
    int fd = fs_open(name, FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC);
    if (fd < 0) return fd;
    int rc = fs_write(fd, data, len);
    (void)fs_close(fd);
    return rc;
}

/* ─────────────────────────── 功能用例 ─────────────────────────── */

static void test_blank_device(void)
{
    t_begin("F1 空设备挂载：E_CRC 但不崩");

    CHECK(prepare_clean() == FS_E_CRC, "全新设备应返回 FS_E_CRC");
    CHECK(fs_file_count() == 0u, "空文件系统应 0 个文件");
    CHECK(fs_used_bytes() == 0u, "空文件系统应 0 字节");
    CHECK(fs_free_bytes() > 0u, "空闲字节应大于 0");

    t_pass();
}

static void test_format(void)
{
    t_begin("F2 format 后可用");

    CHECK(prepare_clean() == FS_E_CRC, "前置：应为空设备");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(fs_file_count() == 0u, "format 后应为空");
    CHECK(fs_generation() == 1u, "format 后代数应为 1，实为 %u", (unsigned)fs_generation());

    t_pass();
}

static void test_write_read_persist(void)
{
    t_begin("F3 写 → commit → 重挂载：内容一致");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");

    const char *msg = "hello fs";
    CHECK(write_file("a.txt", msg, strlen(msg)) == FS_OK, "写失败");
    CHECK(fs_commit() == FS_OK, "commit 失败");

    CHECK(remount() == FS_OK, "重挂载失败");
    CHECK(fs_file_count() == 1u, "重挂载后文件数应为 1");

    int fd = fs_open("a.txt", FS_O_READ);
    CHECK(fd >= 0, "打开失败");
    char buf[32];
    memset(buf, 0, sizeof(buf));
    size_t got = 0;
    CHECK(fs_read(fd, buf, sizeof(buf), &got) == FS_OK, "读失败");
    CHECK(got == strlen(msg), "读到 %u 字节，期望 %u", (unsigned)got, (unsigned)strlen(msg));
    CHECK(memcmp(buf, msg, got) == 0, "内容不一致：%s", buf);
    (void)fs_close(fd);

    t_pass();
}

static void test_open_errors(void)
{
    t_begin("F4 打开错误：不存在/重复创建");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");

    CHECK(fs_open("none.txt", FS_O_READ) == FS_E_NOENT, "不存在应返回 NOENT");

    int fd = fs_open("x.bin", FS_O_WRITE | FS_O_CREATE);
    CHECK(fd >= 0, "创建失败");
    (void)fs_close(fd);

    CHECK(fs_open("x.bin", FS_O_WRITE | FS_O_CREATE | FS_O_EXCL) == FS_E_EXIST,
          "EXCL 未拦住已存在");

    t_pass();
}

static void test_trunc(void)
{
    t_begin("F5 TRUNC 清空内容");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(write_file("t.txt", "0123456789", 10) == FS_OK, "写失败");

    int fd = fs_open("t.txt", FS_O_WRITE | FS_O_TRUNC);
    CHECK(fd >= 0, "TRUNC 打开失败");
    (void)fs_close(fd);

    uint32_t size = 99;
    CHECK(fs_readdir(0u, NULL, 0, &size) == FS_OK, "readdir 失败");
    CHECK(size == 0u, "TRUNC 后大小应为 0，实为 %u", (unsigned)size);

    t_pass();
}

static void test_name_guard(void)
{
    t_begin("F6 文件名校验");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");

    CHECK(fs_open("", FS_O_READ) == FS_E_ARG, "空名未拦住");
    CHECK(fs_open(NULL, FS_O_READ) == FS_E_ARG, "NULL 名未拦住");
    CHECK(fs_open("0123456789abcdef", FS_O_WRITE | FS_O_CREATE) == FS_E_ARG,
          "16 字符名字未拦住（需留结尾 0）");

    t_pass();
}

static void test_file_limit(void)
{
    t_begin("F7 文件数上限");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");

    char name[8];
    for (uint32_t i = 0; i < FS_MAX_FILES; i++) {
        snprintf(name, sizeof(name), "f%u", (unsigned)i);
        int fd = fs_open(name, FS_O_WRITE | FS_O_CREATE);
        CHECK(fd >= 0, "第 %u 个文件创建失败", (unsigned)i);
        (void)fs_close(fd);
    }

    CHECK(fs_file_count() == FS_MAX_FILES, "文件数应为上限 %u", (unsigned)FS_MAX_FILES);
    CHECK(fs_open("overflow", FS_O_WRITE | FS_O_CREATE) == FS_E_NOSPACE,
          "超过上限未返回 NOSPACE");

    t_pass();
}

static void test_file_size_limit(void)
{
    t_begin("F8 单文件大小上限");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");

    int fd = fs_open("big.bin", FS_O_WRITE | FS_O_CREATE);
    CHECK(fd >= 0, "创建失败");

    static uint8_t buf[FS_MAX_FILE_SIZE];
    memset(buf, 0x5A, sizeof(buf));
    CHECK(fs_write(fd, buf, sizeof(buf)) == FS_OK, "写满失败");
    CHECK(fs_write(fd, buf, 1) == FS_E_NOSPACE, "超出单文件上限未拦住");
    (void)fs_close(fd);

    t_pass();
}

static void test_bad_fd(void)
{
    t_begin("F9 非法句柄");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");

    char buf[4];
    size_t got = 0;
    CHECK(fs_read(99, buf, sizeof(buf), &got) == FS_E_BADF, "越界 fd 未拦住");
    CHECK(fs_write(-1, buf, 1) == FS_E_BADF, "负 fd 未拦住");
    CHECK(fs_close(3) == FS_E_BADF, "未打开的 fd 关闭未拦住");
    CHECK(fs_seek(0, 0) == FS_E_BADF, "未打开的 fd seek 未拦住");

    t_pass();
}

static void test_seek_and_partial_read(void)
{
    t_begin("F10 seek 与部分读");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(write_file("p.txt", "0123456789", 10) == FS_OK, "写失败");

    int fd = fs_open("p.txt", FS_O_READ);
    CHECK(fd >= 0, "打开失败");

    CHECK(fs_seek(fd, 2u) == FS_OK, "seek 失败");
    char buf[8];
    memset(buf, 0, sizeof(buf));
    size_t got = 0;
    CHECK(fs_read(fd, buf, 3u, &got) == FS_OK, "读失败");
    CHECK(got == 3u, "应读 3 字节，实为 %u", (unsigned)got);
    CHECK(memcmp(buf, "234", 3) == 0, "偏移读内容不对：%.3s", buf);

    uint32_t pos = 0;
    CHECK(fs_tell(fd, &pos) == FS_OK && pos == 5u, "tell 应为 5，实为 %u", (unsigned)pos);

    CHECK(fs_seek(fd, 99u) == FS_E_ARG, "越过末尾的 seek 未拦住");
    (void)fs_close(fd);

    t_pass();
}

static void test_unlink(void)
{
    t_begin("F11 删除并持久化");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(write_file("d.txt", "xx", 2) == FS_OK, "写失败");
    CHECK(fs_commit() == FS_OK, "commit 失败");

    CHECK(fs_unlink("d.txt") == FS_OK, "删除失败");
    CHECK(fs_unlink("d.txt") == FS_E_NOENT, "重复删除未拦住");
    CHECK(fs_commit() == FS_OK, "删除后 commit 失败");

    CHECK(remount() == FS_OK, "重挂载失败");
    CHECK(fs_open("d.txt", FS_O_READ) == FS_E_NOENT, "重挂载后文件仍在");

    t_pass();
}

static void test_readdir(void)
{
    t_begin("F12 目录枚举");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(write_file("one", "111", 3) == FS_OK, "写 one 失败");
    CHECK(write_file("two", "2222", 4) == FS_OK, "写 two 失败");

    char name[FS_NAME_MAX];
    uint32_t size = 0;

    CHECK(fs_readdir(0u, name, sizeof(name), &size) == FS_OK, "枚举第 1 项失败");
    CHECK(strcmp(name, "one") == 0 && size == 3u, "第 1 项不对：%s/%u", name, (unsigned)size);

    CHECK(fs_readdir(1u, name, sizeof(name), &size) == FS_OK, "枚举第 2 项失败");
    CHECK(strcmp(name, "two") == 0 && size == 4u, "第 2 项不对：%s/%u", name, (unsigned)size);

    CHECK(fs_readdir(2u, name, sizeof(name), &size) == FS_E_NOENT, "越界枚举未报 NOENT");
    CHECK(fs_readdir(0u, name, 2u, NULL) == FS_E_ARG, "缓冲区过小未拦住");

    t_pass();
}

static void test_grow_middle_node(void)
{
    t_begin("F13 中间文件扩展（搬到末尾）");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(write_file("first", "aaa", 3) == FS_OK, "写 first 失败");
    CHECK(write_file("second", "bb", 2) == FS_OK, "写 second 失败");

    /* first 不是最后一个节点，扩展必须触发重排 */
    int fd = fs_open("first", FS_O_WRITE);
    CHECK(fd >= 0, "打开失败");
    CHECK(fs_seek(fd, 3u) == FS_OK, "seek 到末尾失败");
    CHECK(fs_write(fd, "ZZZ", 3) == FS_OK, "扩展写失败");
    (void)fs_close(fd);

    /* 两个文件的内容都必须完好——重排最容易在这里出错 */
    char buf[16];
    size_t got = 0;
    memset(buf, 0, sizeof(buf));
    int f1 = fs_open("first", FS_O_READ);
    CHECK(f1 >= 0, "打开 first 失败");
    CHECK(fs_read(f1, buf, sizeof(buf), &got) == FS_OK, "读 first 失败");
    CHECK(got == 6u && memcmp(buf, "aaaZZZ", 6) == 0, "first 内容被破坏：%.6s", buf);
    (void)fs_close(f1);

    memset(buf, 0, sizeof(buf));
    int f2 = fs_open("second", FS_O_READ);
    CHECK(f2 >= 0, "打开 second 失败");
    CHECK(fs_read(f2, buf, sizeof(buf), &got) == FS_OK, "读 second 失败");
    CHECK(got == 2u && memcmp(buf, "bb", 2) == 0, "second 内容被破坏：%.2s", buf);
    (void)fs_close(f2);

    t_pass();
}

static void test_generation(void)
{
    t_begin("F14 代数递增与页轮换");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");

    uint32_t g1 = fs_generation();
    uint32_t p1 = fs_active_page();
    CHECK(fs_commit() == FS_OK, "commit 失败");
    uint32_t g2 = fs_generation();
    uint32_t p2 = fs_active_page();

    CHECK(g2 == g1 + 1u, "代数应 +1：%u -> %u", (unsigned)g1, (unsigned)g2);
    CHECK(p2 != p1, "页未轮换：%u -> %u", (unsigned)p1, (unsigned)p2);

    t_pass();
}

/* ─────────────────────────── 掉电用例 ─────────────────────────── */

static void test_power_loss_keeps_old_page(void)
{
    t_begin("F15 掉电一致性：commit 失败后旧页仍有效");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(write_file("cfg.txt", "v1", 2) == FS_OK, "写 v1 失败");
    CHECK(fs_commit() == FS_OK, "commit v1 失败");

    /* 改成 v2，但落盘时模拟擦除失败（等价于 commit 中途掉电） */
    CHECK(write_file("cfg.txt", "v2-longer", 9) == FS_OK, "写 v2 失败");
    hdf_flash_fail_next(1);
    CHECK(fs_commit() == FS_E_IO, "注入失败后 commit 竟然成功");

    /* 重启：必须还能读出 v1，而不是空文件或两页皆坏 */
    int rc = remount();
    CHECK(rc == FS_OK, "掉电后重挂载失败：%d", rc);

    int fd = fs_open("cfg.txt", FS_O_READ);
    CHECK(fd >= 0, "旧文件丢了");
    char buf[16];
    memset(buf, 0, sizeof(buf));
    size_t got = 0;
    CHECK(fs_read(fd, buf, sizeof(buf), &got) == FS_OK, "读失败");
    CHECK(got == 2u && memcmp(buf, "v1", 2) == 0, "旧内容被破坏：%.9s", buf);
    (void)fs_close(fd);

    t_pass();
}

static void test_both_pages_bad(void)
{
    t_begin("F16 两页皆坏：返回 E_CRC 且不崩");

    CHECK(prepare_clean() == FS_E_CRC, "前置失败");
    CHECK(fs_format() == FS_OK, "format 失败");
    CHECK(write_file("x", "1", 1) == FS_OK, "写失败");
    CHECK(fs_commit() == FS_OK, "commit 失败");

    /* 直接把 fs 的两页（page2/3 = 8192..16384）擦掉 = 两份元数据全丢 */
    hdf_device_t dev = hdf_device_get_role("storage.main");
    CHECK(dev != NULL, "取 flash 失败");
    const flash_ops_t *f = HDF_SERVICE_GET(dev, HDF_IFACE_FLASH, 1, 1, flash_ops_t);
    CHECK(f != NULL, "取 flash ops 失败");

    uint32_t esz = (f->erase_size != NULL) ? f->erase_size(dev) : 4096u;
    if (esz == 0u) esz = 4096u;
    for (uint32_t base = 8192u; base < 16384u; base += 4096u)
        for (uint32_t off = 0; off < 4096u; off += esz)
            (void)f->erase(dev, base + off, esz);
    (void)hdf_device_put(dev);

    fs_reset();
    int rc = fs_init();
    CHECK(rc == FS_E_CRC, "两页皆坏应返回 E_CRC，实为 %d", rc);
    CHECK(fs_file_count() == 0u, "坏盘后应为空文件系统");

    t_pass();
}

int main(void)
{
    printf("=== 组件 fs 验证（POSIX 子集 + A/B 双页）===\n");
    printf("分区：page2/3（page0/1 属 kv），不共用页\n\n");

    test_blank_device();
    test_format();
    test_write_read_persist();
    test_open_errors();
    test_trunc();
    test_name_guard();
    test_file_limit();
    test_file_size_limit();
    test_bad_fd();
    test_seek_and_partial_read();
    test_unlink();
    test_readdir();
    test_grow_middle_node();
    test_generation();
    test_power_loss_keeps_old_page();
    test_both_pages_bad();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
