/*
 * test_audio.c —— 音频子系统（V0.8 / V8-13）
 *
 * 覆盖：无设备 NODEV · mock codec 上 open(48k/2ch/16bit) → write 正弦帧 →
 *       close；参数与字节数正确 · 音量 · 环形缓冲上限 · dump · 可选录音
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include "eos_subsys.h"
#include "kal.h"
#include "fnd_err.h"
#include "fnd_devmgr.h"
#include "driver_framework.h"
#include "audio.h"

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

static void wait_ms(int ms)
{
    for (int i = 0; i < ms; i++) (void)osal_thread_sleep_us(1000, NULL);
}

/* ── mock codec ── */
static int      g_open_calls, g_close_calls, g_write_calls, g_vol_calls;
static uint32_t g_open_rate = 999;
static uint8_t  g_open_ch, g_open_bits, g_vol_pct;
static size_t   g_write_bytes;
static uint8_t  g_write_first[4];
static int      g_read_calls;

static int mock_open(hdf_device_t dev, uint32_t rate, uint8_t ch, uint8_t bits)
{
    (void)dev;
    g_open_calls++;
    g_open_rate = rate;
    g_open_ch = ch;
    g_open_bits = bits;
    return HDF_OK;
}

static int mock_close(hdf_device_t dev)
{
    (void)dev;
    g_close_calls++;
    return HDF_OK;
}

static int mock_write(hdf_device_t dev, const void *pcm, size_t bytes, uint32_t timeout_ms)
{
    (void)dev; (void)timeout_ms;
    g_write_calls++;
    g_write_bytes = bytes;
    if (pcm != NULL && bytes >= sizeof(g_write_first))
        memcpy(g_write_first, pcm, sizeof(g_write_first));
    return HDF_OK;
}

static int mock_read(hdf_device_t dev, void *pcm, size_t bytes, uint32_t timeout_ms)
{
    (void)dev; (void)timeout_ms;
    g_read_calls++;
    if (pcm != NULL && bytes > 0) memset(pcm, 0x5A, bytes);
    return HDF_OK;
}

static int mock_set_param(hdf_device_t dev, uint32_t rate, uint8_t ch, uint8_t bits)
{
    (void)dev; (void)rate; (void)ch; (void)bits;
    return HDF_OK;
}

static int mock_volume(hdf_device_t dev, uint8_t pct)
{
    (void)dev;
    g_vol_calls++;
    g_vol_pct = pct;
    return HDF_OK;
}

static const audio_ops_t g_mock_ops = {
    mock_open, mock_close, mock_write, mock_read, mock_set_param, mock_volume
};

static int mock_bind(hdf_device_t dev)
{
    dev->service_type = HDF_IFACE_AUDIO;
    dev->service_abi  = HDF_ABI_AUDIO;
    dev->service_ops  = &g_mock_ops;
    return HDF_OK;
}

static const hdf_driver_entry_t g_mock_driver = {
    .name = "mock_codec", .bind = mock_bind, .init = NULL, .release = NULL,
};

static const hdf_device_desc_t g_mock_desc = {
    .path = "/dev/mock/codec", .driver = "mock_codec",
    .role = "audio.codec", .init_level = HDF_INIT_DEVICE,
};

static int setup_device(int present)
{
    audio_reset();
    fnd_devmgr_reset();
    hdf_registry_reset();
    g_open_calls = g_close_calls = g_write_calls = g_vol_calls = 0;
    g_open_rate = 999; g_open_ch = 0; g_open_bits = 0; g_vol_pct = 0;
    g_write_bytes = 0; g_read_calls = 0;
    memset(g_write_first, 0, sizeof(g_write_first));
    if (!present) return 0;
    if (hdf_driver_register(&g_mock_driver) != HDF_OK) return -1;
    if (hdf_device_register(&g_mock_desc) != HDF_OK) return -2;
    if (hdf_device_probe(&g_mock_desc) != HDF_OK) return -3;
    return 0;
}

static void test_no_device(void)
{
    t_begin("A1 无设备返回 NODEV");

    CHECK(setup_device(0) == 0, "setup 失败");
    CHECK(audio_out_open(48000, 2, 16) == FND_E_NODEV, "无设备 open 应 NODEV");
    CHECK(audio_out_close() == FND_E_STATE, "未开流 close 应 E_STATE");
    uint8_t b[4] = {1,2,3,4};
    CHECK(audio_out_write(b, sizeof(b)) == FND_E_STATE, "未开流 write 应 E_STATE");

    t_pass();
}

static void test_open_write_close(void)
{
    t_begin("A2 mock codec：open(48k/2ch/16bit) → write 一帧正弦 → close");

    CHECK(setup_device(1) == 0, "setup 失败");

    CHECK(audio_out_open(0, 2, 16) == FND_E_INVAL, "rate=0 应 INVAL");
    CHECK(audio_out_open(48000, 3, 16) == FND_E_INVAL, "ch=3 应 INVAL");
    CHECK(audio_out_open(48000, 2, 24) == FND_E_INVAL, "bits=24 应 INVAL");

    CHECK(audio_out_open(48000, 2, 16) == FND_OK, "open 失败");
    CHECK(g_open_calls == 1, "codec open 未调用");
    CHECK(g_open_rate == 48000 && g_open_ch == 2 && g_open_bits == 16,
          "参数不对：rate=%u ch=%u bits=%u",
          (unsigned)g_open_rate, (unsigned)g_open_ch, (unsigned)g_open_bits);
    CHECK(audio_out_open(48000, 2, 16) == FND_E_STATE, "重复开流应 E_STATE");
    CHECK(g_vol_calls == 1 && g_vol_pct == 80, "开流应下发默认音量 80（calls=%d pct=%u）",
          g_vol_calls, (unsigned)g_vol_pct);

    CHECK(audio_set_volume(55) == FND_OK, "set_volume 失败");
    CHECK(g_vol_calls == 2 && g_vol_pct == 55, "音量未下发（%u）", (unsigned)g_vol_pct);
    CHECK(audio_set_volume(101) == FND_E_INVAL, "音量 >100 应 INVAL");

    /* 一帧 440 Hz 正弦（48k/2ch/16bit，32 个采样帧 = 128 字节） */
    int16_t pcm[64];
    for (int i = 0; i < 32; i++) {
        double s = sin(2.0 * 3.14159265358979323846 * 440.0 * (double)i / 48000.0);
        int16_t v = (int16_t)(s * 10000.0);
        pcm[2 * i] = v;
        pcm[2 * i + 1] = v;
    }
    CHECK(audio_out_write((const uint8_t *)pcm, sizeof(pcm)) == FND_OK, "write 失败");
    CHECK(g_write_calls == 1, "codec write 未调用");
    CHECK(g_write_bytes == sizeof(pcm), "写入字节数不对：%u（应为 %u）",
          (unsigned)g_write_bytes, (unsigned)sizeof(pcm));
    CHECK(memcmp(g_write_first, pcm, sizeof(g_write_first)) == 0, "PCM 数据不对");
    CHECK(audio_out_bytes() == (uint32_t)sizeof(pcm), "累计字节数不对");

    CHECK(audio_out_write((const uint8_t *)pcm, AUDIO_RING_BYTES + 1u) == FND_E_NOMEM,
          "超过环形缓冲应 NOMEM");
    CHECK(audio_out_write(NULL, 4) == FND_E_INVAL, "pcm NULL 应 INVAL");

    char buf[128];
    CHECK(audio_dump(buf, 8) == 0u, "小缓冲 dump 应返回 0");
    CHECK(audio_dump(buf, sizeof(buf)) > 0u, "dump 失败");
    CHECK(strstr(buf, "rate=48000") != NULL && strstr(buf, "bytes=128") != NULL,
          "dump 内容不对：%s", buf);

    CHECK(audio_out_close() == FND_OK, "close 失败");
    CHECK(g_close_calls == 1, "codec close 未调用");
    CHECK(audio_out_close() == FND_E_STATE, "重复 close 应 E_STATE");
    CHECK(g_write_calls == 1, "close 后不应再写");

    /* 重新开流 |
     * 关闭后计数清零，可再次打开 */
    CHECK(audio_out_open(44100, 1, 8) == FND_OK, "重新 open 失败");
    CHECK(g_open_calls == 2 && g_open_rate == 44100 && g_open_ch == 1 && g_open_bits == 8,
          "重新开流参数不对");
    CHECK(audio_out_close() == FND_OK, "关闭失败");

    t_pass();
}

#if EOS_SUB_RUNTIME
static int g_in_cb_hits;

static void on_in_dummy(const uint8_t *pcm, size_t bytes, void *arg)
{
    (void)pcm; (void)bytes; (void)arg;
    g_in_cb_hits++;
}
#endif

static void test_recording_optional(void)
{
    t_begin("A3 可选录音（runtime 启用时）");

    CHECK(setup_device(1) == 0, "setup 失败");

#if EOS_SUB_RUNTIME
    g_in_cb_hits = 0;
    CHECK(audio_in_start(NULL, NULL) == FND_E_INVAL, "cb NULL 应 INVAL");
    CHECK(audio_in_start(on_in_dummy, NULL) == FND_OK, "in_start 失败");
    wait_ms(100);
    CHECK(g_read_calls >= 1, "录音定时器未读取 codec");
    CHECK(g_in_cb_hits >= 1, "录音回调未被调用");
    CHECK(audio_in_stop() == FND_OK, "stop 失败");
    CHECK(audio_in_stop() == FND_E_STATE, "重复 stop 应 E_STATE");
#endif

    t_pass();
}

int main(void)
{
    printf("=== audio 音频子系统（V0.8）===\n");

    test_no_device();
    test_open_write_close();
    test_recording_optional();

    audio_reset();
    fnd_devmgr_reset();
    hdf_registry_reset();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
