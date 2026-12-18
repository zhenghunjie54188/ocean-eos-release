/*
 * audio.c —— 音频子系统实现（enhanced 集）
 *
 * 缓冲：静态环形 PCM 缓冲 4 KB（AUDIO_RING_BYTES，可配）；写一帧先入环再交
 * audio_if.h 的 write 输出。录音为可选，走 runtime 定时器轮询 read。
 */

#include <string.h>
#include <stdio.h>

#include "eos_subsys.h"
#include "audio.h"
#include "fnd_err.h"
#if EOS_SUB_HARDWARE
#include "fnd_devmgr.h"
#include "hdf_types.h"
#include "hdf_system_if.h"
#include "audio_if.h"
#endif
#if EOS_SUB_RUNTIME
#include "fnd_timer.h"
#endif
#include "samgr.h"

#if EOS_SUB_HARDWARE
/* 与 devmgr.c 的 struct fnd_dev 布局一致（同 devio.c 约定） */
struct fnd_dev_layout {
    hdf_device_t h;
    uint8_t      used;
};
#define TO_HDF(d) (((const struct fnd_dev_layout *)(d))->h)
#endif

static uint8_t  g_ring[AUDIO_RING_BYTES];
static uint32_t g_bytes_out;
static uint32_t g_rate;
static uint8_t  g_ch;
static uint8_t  g_bits;
static uint8_t  g_vol = 80u;
static uint8_t  g_open;

#if EOS_SUB_HARDWARE
static fnd_dev_t          g_dev;
static const audio_ops_t *g_ops;
#endif

#if EOS_SUB_HARDWARE && EOS_SUB_RUNTIME
static fnd_dev_t          g_in_dev;
static const audio_ops_t *g_in_ops;
static audio_in_cb_t      g_in_cb;
static void              *g_in_arg;
static fnd_timer_t        g_in_timer;
static uint8_t            g_in_on;
#endif

int audio_out_open(uint32_t rate, uint8_t ch, uint8_t bits)
{
    if (rate == 0u || (ch != 1u && ch != 2u) || (bits != 8u && bits != 16u))
        return FND_E_INVAL;
    if (g_open) return FND_E_STATE;

#if EOS_SUB_HARDWARE
    fnd_dev_t dev = fnd_devmgr_get_role("audio.codec");
    if (dev == NULL) return FND_E_NODEV;

    const audio_ops_t *ops = (const audio_ops_t *)hdf_service_check(
        TO_HDF(dev), HDF_IFACE_AUDIO, HDF_ABI_AUDIO, HDF_ABI_AUDIO);
    if (ops == NULL || ops->open == NULL) {
        (void)fnd_devmgr_put(dev);
        return FND_E_NOOPS;
    }
    if (ops->open(TO_HDF(dev), rate, ch, bits) != HDF_OK) {
        (void)fnd_devmgr_put(dev);
        return FND_E_STATE;
    }

    g_dev       = dev;
    g_ops       = ops;
    g_rate      = rate;
    g_ch        = ch;
    g_bits      = bits;
    g_bytes_out = 0;
    g_open      = 1;
    if (g_ops->volume != NULL) (void)g_ops->volume(TO_HDF(g_dev), g_vol);
    return FND_OK;
#else
    (void)rate; (void)ch; (void)bits;
    return FND_E_NODEV;
#endif
}

int audio_out_write(const uint8_t *pcm, size_t bytes)
{
    if (pcm == NULL || bytes == 0u) return FND_E_INVAL;
    if (!g_open) return FND_E_STATE;
    if (bytes > AUDIO_RING_BYTES) return FND_E_NOMEM;

#if EOS_SUB_HARDWARE
    if (g_ops == NULL || g_ops->write == NULL) return FND_E_NOOPS;
    memcpy(g_ring, pcm, bytes);                /* 入环（环形缓冲的静态暂存区） */
    if (g_ops->write(TO_HDF(g_dev), g_ring, bytes, 1000u) != HDF_OK)
        return FND_E_STATE;
    g_bytes_out += (uint32_t)bytes;
    return FND_OK;
#else
    (void)pcm; (void)bytes;
    return FND_E_NODEV;
#endif
}

int audio_out_close(void)
{
    if (!g_open) return FND_E_STATE;
#if EOS_SUB_HARDWARE
    if (g_ops != NULL && g_ops->close != NULL)
        (void)g_ops->close(TO_HDF(g_dev));
    if (g_dev != NULL) (void)fnd_devmgr_put(g_dev);
    g_dev = NULL;
    g_ops = NULL;
#endif
    g_open = 0;
    return FND_OK;
}

int audio_set_volume(uint8_t pct)
{
    if (pct > 100u) return FND_E_INVAL;
    g_vol = pct;
    if (!g_open) return FND_E_STATE;
#if EOS_SUB_HARDWARE
    if (g_ops == NULL || g_ops->volume == NULL) return FND_E_UNSUP;
    if (g_ops->volume(TO_HDF(g_dev), pct) != HDF_OK) return FND_E_STATE;
    return FND_OK;
#else
    return FND_E_NODEV;
#endif
}

#if EOS_SUB_HARDWARE && EOS_SUB_RUNTIME
static void audio_in_tick(void *arg)
{
    (void)arg;
    if (!g_in_on || g_in_ops == NULL || g_in_ops->read == NULL) return;
    uint8_t buf[AUDIO_IN_BUF_BYTES];
    if (g_in_ops->read(TO_HDF(g_in_dev), buf, sizeof(buf), 0u) == HDF_OK) {
        if (g_in_cb != NULL) g_in_cb(buf, sizeof(buf), g_in_arg);
    }
}
#endif

int audio_in_start(audio_in_cb_t cb, void *arg)
{
    if (cb == NULL) return FND_E_INVAL;
#if EOS_SUB_HARDWARE && EOS_SUB_RUNTIME
    if (g_in_on) return FND_E_STATE;

    fnd_dev_t dev = fnd_devmgr_get_role("audio.codec");
    if (dev == NULL) return FND_E_NODEV;
    const audio_ops_t *ops = (const audio_ops_t *)hdf_service_check(
        TO_HDF(dev), HDF_IFACE_AUDIO, HDF_ABI_AUDIO, HDF_ABI_AUDIO);
    if (ops == NULL || ops->read == NULL) {
        (void)fnd_devmgr_put(dev);
        return FND_E_NOOPS;
    }
    if (fnd_timer_create(&g_in_timer, "audio_in", audio_in_tick, NULL,
                         10000ull, 1u) != FND_OK) {
        (void)fnd_devmgr_put(dev);
        return FND_E_NOMEM;
    }
    if (fnd_timer_start(g_in_timer, 10000ull) != FND_OK) {
        (void)fnd_timer_destroy(g_in_timer);
        (void)fnd_devmgr_put(dev);
        return FND_E_STATE;
    }
    g_in_dev = dev;
    g_in_ops = ops;
    g_in_cb  = cb;
    g_in_arg = arg;
    g_in_on  = 1;
    return FND_OK;
#else
    (void)cb; (void)arg;
    return FND_E_UNSUP;
#endif
}

int audio_in_stop(void)
{
#if EOS_SUB_HARDWARE && EOS_SUB_RUNTIME
    if (!g_in_on) return FND_E_STATE;
    (void)fnd_timer_stop(g_in_timer);
    (void)fnd_timer_destroy(g_in_timer);
    if (g_in_dev != NULL) (void)fnd_devmgr_put(g_in_dev);
    g_in_dev = NULL;
    g_in_ops = NULL;
    g_in_cb  = NULL;
    g_in_arg = NULL;
    g_in_on  = 0;
    return FND_OK;
#else
    return FND_E_STATE;
#endif
}

uint32_t audio_out_bytes(void)
{
    return g_bytes_out;
}

uint32_t audio_dump(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0u) return 0u;
    int n = snprintf(buf, cap,
                     "state=%s rate=%u ch=%u bits=%u vol=%u bytes=%u\n",
                     g_open ? "open" : "closed",
                     (unsigned)g_rate, (unsigned)g_ch, (unsigned)g_bits,
                     (unsigned)g_vol, (unsigned)g_bytes_out);
    if (n < 0 || (size_t)n >= cap) {
        buf[0] = '\0';
        return 0u;
    }
    return (uint32_t)n;
}

void audio_reset(void)
{
    if (g_open) (void)audio_out_close();
    (void)audio_in_stop();
#if EOS_SUB_HARDWARE
    g_dev = NULL;
    g_ops = NULL;
#endif
    g_open      = 0;
    g_bytes_out = 0;
    g_rate      = 0;
    g_ch        = 0;
    g_bits      = 0;
    g_vol       = 80u;
    memset(g_ring, 0, sizeof(g_ring));
}

typedef struct {
    int (*out_open)(uint32_t, uint8_t, uint8_t);
    int (*out_write)(const uint8_t *, size_t);
    int (*out_close)(void);
    int (*set_volume)(uint8_t);
    int (*in_start)(audio_in_cb_t, void *);
    uint32_t (*dump)(char *, size_t);
} audio_svc_ops_t;

static const audio_svc_ops_t g_audio_ops = {
    audio_out_open, audio_out_write, audio_out_close,
    audio_set_volume, audio_in_start, audio_dump
};

int audio_register_svc(void)
{
    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id         = SA_ID_AUDIO;
    d.name       = "audio";
    d.iface_type = "audio_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_READY;
    d.iface      = &g_audio_ops;
    return samgr_register_ready(&d);
}
