/**
 * @file gui.h
 * @brief 图形子系统（enhanced 集 / SAMGR SA_ID_GUI，V0.8 做实）
 * @ingroup group_fnd_enh
 */

/*
 * gui.h —— 图形子系统（enhanced 集 / SAMGR SA_ID_GUI，V0.8 做实）
 *
 * 职责：单缓冲 + 脏矩形 + 最小控件（清屏 / 矩形 / 文本 / 进度条）→ 经 display HDI 输出。
 * 默认 128×64 单色（1 bpp，1 KB 帧缓冲）；不做多字号/抗锯齿/alpha/窗口管理/触摸。
 */

#ifndef GUI_H
#define GUI_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef GUI_MAX_W
#define GUI_MAX_W 128u
#endif
#ifndef GUI_MAX_H
#define GUI_MAX_H 64u
#endif
#define GUI_FB_BYTES ((GUI_MAX_W + 7u) / 8u * GUI_MAX_H)

/** 初始化（取 display.primary 设备并 init/开背光）。
 * @pre  w/h 在 1..GUI_MAX_W / 1..GUI_MAX_H；bpp == 1（单色）；底屏角色存在
 * @post 成功返回 FND_OK；无显示设备返回 FND_E_NODEV；bpp 不支持返回 FND_E_UNSUP；
 *       重复初始化返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_init(uint16_t w, uint16_t h, uint8_t bpp);

/** 反初始化（归还设备引用、复位状态）。
 * @pre  无
 * @post 未初始化也返回 FND_OK
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_deinit(void);

/** 清屏（写帧缓冲并调 display fill）。
 * @pre  gui_init 已成功
 * @post 返回 FND_OK；未初始化返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_clear(uint16_t color);

/** 矩形填充（坐标越界自动夹紧，不越写帧缓冲）。
 * @pre  gui_init 已成功；w/h 可为 0（无操作）
 * @post 返回 FND_OK；未初始化返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);

/** 绘制文本（5×7 内置字体；小写按大写渲染；越界部分裁剪）。
 * @pre  gui_init 已成功；str 非 NULL
 * @post 返回 FND_OK；未初始化返回 FND_E_STATE；str 空返回 FND_E_INVAL
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_draw_text(uint16_t x, uint16_t y, const char *str, uint16_t color);

/** 进度条（pct 0..100，超界夹紧；内部用矩形填充）。
 * @pre  gui_init 已成功；w >= 2、h >= 2
 * @post 返回 FND_OK；未初始化返回 FND_E_STATE；尺寸非法返回 FND_E_INVAL
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_progress(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t pct);

/** 刷新：把帧缓冲经 display blit 输出（无脏区域时跳过）。
 * @pre  gui_init 已成功
 * @post 返回 FND_OK；未初始化返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_flush(void);

/** 登记到 SAMGR（SA_ID_GUI / READY 阶段）。
 * @pre  无
 * @post 已注册返回 FND_OK
 * @isr  禁止
 * 上下文：任务上下文 */
int gui_register_svc(void);

#ifdef __cplusplus
}
#endif

#endif /* GUI_H */
