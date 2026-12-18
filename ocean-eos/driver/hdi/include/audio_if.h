/**
 * @file audio_if.h
 * @brief 音频服务契约（HDI，器件类，V0.8 新增）
 * @ingroup group_hdf_audio
 */

/*
 * audio_if.h —— 音频服务契约（HDI，器件类，V0.8 新增）
 *
 * 覆盖最小 PCM 播放/录音能力：开流 → 写/读 PCM → 参数/音量 → 关流。
 * 不做编解码、混音、多路同时输出（13 §8.3）。
 */

#ifndef HDF_AUDIO_IF_H
#define HDF_AUDIO_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 器件级 @isr 禁止 @life 调用期 dev 须 READY 且持引用 */
typedef struct {
    int (*open)(hdf_device_t dev, uint32_t rate, uint8_t ch, uint8_t bits);
    int (*close)(hdf_device_t dev);
    int (*write)(hdf_device_t dev, const void *pcm, size_t bytes, uint32_t timeout_ms);
    int (*read)(hdf_device_t dev, void *pcm, size_t bytes, uint32_t timeout_ms);
    int (*set_param)(hdf_device_t dev, uint32_t rate, uint8_t ch, uint8_t bits);
    int (*volume)(hdf_device_t dev, uint8_t pct);
} audio_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_AUDIO_IF_H */
