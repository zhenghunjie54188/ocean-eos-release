/**
 * @file audio.h
 * @brief 音频子系统（enhanced 集 / SAMGR SA_ID_AUDIO，V0.8 新增）
 * @ingroup group_fnd_enh
 */

/*
 * audio.h —— 音频子系统（enhanced 集 / SAMGR SA_ID_AUDIO，V0.8 新增）
 *
 * 职责：PCM 播放（+ 可选录音）：开流 → 写 PCM → 音量 → 关流。
 * 依赖设备角色 "audio.codec" 与新增的 audio_if.h HDI。
 * 不做 MP3/AAC 解码、混音/音效、MIDI、多路同时输出（13 §8.3）。
 */

#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef AUDIO_RING_BYTES
#define AUDIO_RING_BYTES 4096u
#endif
#ifndef AUDIO_IN_BUF_BYTES
#define AUDIO_IN_BUF_BYTES 128u
#endif

typedef void (*audio_in_cb_t)(const uint8_t *pcm, size_t bytes, void *arg);

/** 打开输出流（取 audio.codec 设备并调 open(rate,ch,bits)）。
 * @pre  rate > 0；ch 为 1 或 2；bits 为 8 或 16
 * @post 成功返回 FND_OK；无设备返回 FND_E_NODEV；参数错返回 FND_E_INVAL；已开流返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int audio_out_open(uint32_t rate, uint8_t ch, uint8_t bits);

/** 写一帧 PCM 数据（经环形缓冲转交 codec 的 write）。
 * @pre  已开流；pcm 非 NULL；bytes > 0 且 <= AUDIO_RING_BYTES
 * @post 成功返回 FND_OK 并累计字节数；超缓冲返回 FND_E_NOMEM；未开流返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int audio_out_write(const uint8_t *pcm, size_t bytes);

/** 关闭输出流并归还设备引用。
 * @pre  已开流
 * @post 成功关闭返回 FND_OK；未开流返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int audio_out_close(void);

/** 设置音量（0..100）。
 * @pre  已开流；pct <= 100
 * @post 成功返回 FND_OK；无设备返回 FND_E_NODEV；未开流返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int audio_set_volume(uint8_t pct);

/** 启动录音（可选；需 runtime 定时器）。
 * @pre  cb 非 NULL；设备角色 audio.codec 存在
 * @post 成功返回 FND_OK；无设备返回 FND_E_NODEV；裁掉 hard/runtime 返回 FND_E_UNSUP
 * @isr  禁止
 * 上下文：任务上下文 */
int audio_in_start(audio_in_cb_t cb, void *arg);

/** 停止录音。
 * @pre  无
 * @post 停止成功返回 FND_OK；未启动返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int audio_in_stop(void);

/** 诊断 dump（状态 / 参数 / 累计字节数）。
 * @pre  buf 非 NULL 且 cap > 0
 * @post 成功写入并返回字节数（不含 0）；cap 不足返回 0 不写半截
 * @isr  禁止
 * 上下文：任务上下文 */
uint32_t audio_dump(char *buf, size_t cap);

/** 累计输出字节数（诊断/测试）。
 * @pre  无
 * @post 返回自本次开流以来成功 write 的总字节数
 * @isr  允许（只读）
 * 上下文：任意 */
uint32_t audio_out_bytes(void);

/** 复位全部状态并关闭流（单测用）。
 * @pre  无
 * @post 流关闭、计数清零、音量回到默认 80
 * @isr  禁止
 * 上下文：任务上下文（单测） */
void audio_reset(void);

/** 登记到 SAMGR（SA_ID_AUDIO / READY 阶段）。
 * @pre  无
 * @post 已注册返回 FND_OK
 * @isr  禁止
 * 上下文：任务上下文 */
int audio_register_svc(void);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_H */
