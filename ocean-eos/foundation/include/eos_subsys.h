/**
 * @file eos_subsys.h
 * @brief 子系统集开关（编译期裁剪）
 * @ingroup group_fnd_core
 */

/*
 * eos_subsys.h —— 子系统集开关（编译期裁剪）
 *
 * 谁定义这些宏：
 *   CMake 由 foundation/subsystems/ 下的 json 生成 EOS_SUB_* 定义并挂在 eos_fnd 上
 *   （PUBLIC）。这里是**兜底默认值**，作用有两个：
 *     ① 让 `-Wundef` 不把所有 `#if EOS_SUB_XXX` 报成 warning
 *     ② 脱离 CMake 单独编译某几个 .c（手工排查、单独 gcc）时是全开的合理默认
 *
 * 为什么默认是"全开"而不是"全关"：
 *   默认关掉会让"忘了传开关"变成"链接期少一堆符号"，报错指不回配置；
 *   默认全开时忘了传开关只是编多了东西，是安全方向。
 *
 * 新增一个集：先改工具链的 resolve_subsystems.py（SET_STAGE 与 json 的 macro 字段
 * 必须一致），再在本文件加一行兜底默认值。
 */

#ifndef EOS_SUBSYS_H
#define EOS_SUBSYS_H

#ifdef __cplusplus
extern "C" {
#endif

#ifndef EOS_SUB_CORE_BASE
#define EOS_SUB_CORE_BASE 1
#endif

#ifndef EOS_SUB_RUNTIME
#define EOS_SUB_RUNTIME 1
#endif

#ifndef EOS_SUB_HARDWARE
#define EOS_SUB_HARDWARE 1
#endif

#ifndef EOS_SUB_ENHANCED
#define EOS_SUB_ENHANCED 1
#endif

/* ── 成员级开关（V0.9：集内子系统/成员可单独裁剪）─────────────────────
 * CMake 由 resolve_subsystems.py 生成 EOS_MBR_<成员>=0/1 并挂到 eos_fnd；
 * 这里给兜底默认值：未定义时跟随所属集的开关（脱离 CMake 单编仍全开）。
 * 源码里跨成员引用一律用 EOS_MBR_* 守卫，而不是集宏。 */
#ifndef EOS_MBR_SAMGR
#define EOS_MBR_SAMGR EOS_SUB_CORE_BASE
#endif
#ifndef EOS_MBR_IPC
#define EOS_MBR_IPC EOS_SUB_CORE_BASE
#endif
#ifndef EOS_MBR_BASE
#define EOS_MBR_BASE EOS_SUB_CORE_BASE
#endif
#ifndef EOS_MBR_RUNTIME
#define EOS_MBR_RUNTIME EOS_SUB_RUNTIME
#endif
#ifndef EOS_MBR_LOG
#define EOS_MBR_LOG EOS_SUB_RUNTIME
#endif
#ifndef EOS_MBR_CONFIG
#define EOS_MBR_CONFIG EOS_SUB_RUNTIME
#endif
#ifndef EOS_MBR_EVENT
#define EOS_MBR_EVENT EOS_SUB_RUNTIME
#endif
#ifndef EOS_MBR_DEVMGR
#define EOS_MBR_DEVMGR EOS_SUB_HARDWARE
#endif
#ifndef EOS_MBR_SENSOR
#define EOS_MBR_SENSOR EOS_SUB_HARDWARE
#endif
#ifndef EOS_MBR_NET
#define EOS_MBR_NET EOS_SUB_HARDWARE
#endif
#ifndef EOS_MBR_FS
#define EOS_MBR_FS EOS_SUB_ENHANCED
#endif
#ifndef EOS_MBR_KV
#define EOS_MBR_KV EOS_SUB_ENHANCED
#endif
#ifndef EOS_MBR_OTA
#define EOS_MBR_OTA EOS_SUB_ENHANCED
#endif
#ifndef EOS_MBR_PROTO
#define EOS_MBR_PROTO EOS_SUB_ENHANCED
#endif
#ifndef EOS_MBR_GUI
#define EOS_MBR_GUI EOS_SUB_ENHANCED
#endif
#ifndef EOS_MBR_AUDIO
#define EOS_MBR_AUDIO EOS_SUB_ENHANCED
#endif
#ifndef EOS_MBR_DIST
#define EOS_MBR_DIST EOS_SUB_ENHANCED
#endif

#ifdef __cplusplus
}
#endif

#endif /* EOS_SUBSYS_H */
