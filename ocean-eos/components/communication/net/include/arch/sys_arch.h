/*
 * arch/sys_arch.h —— lwIP 的系统抽象类型（V0.2 / W3）
 *
 * 只用**不透明指针**，不在这里暴露 OSAL 类型。
 * 理由：lwIP 的每个 .c 都会包含 arch/sys_arch.h，若这里 include osal.h，
 * 整个 lwIP 就被绑死在 OSAL 上，"哪天想换掉 sys_arch 单独用 lwIP"这条退路就没了。
 * 真正的 OSAL 调用集中在 sys_arch.c，一个文件。
 */

#ifndef LWIP_ARCH_SYS_ARCH_H
#define LWIP_ARCH_SYS_ARCH_H

#include <stddef.h>
#include <stdint.h>

/* 只为拿到 u32_t。lwip/arch.h 是 lwIP 自己的头，不是 OSAL —— 上面"不暴露
 * OSAL 类型"的约束仍然成立。 */
#include "lwip/arch.h"

typedef void *sys_sem_t;
typedef void *sys_mutex_t;
typedef void *sys_mbox_t;
typedef void *sys_thread_t;

/* 临界区保护值：与 osal_crit_key_t 同宽（uint32_t） */
typedef uint32_t sys_prot_t;

#define SYS_MBOX_NULL   NULL
#define SYS_SEM_NULL    NULL
#define SYS_MUTEX_NULL  NULL

/* 当前毫秒时间。必须由 port 在这里声明 ——
 *
 * 当前 vendor 的 lwip/sys.h 里**没有** sys_now 的原型，而 lwipopts.h 的
 * LWIP_RAND() 和 lwIP 内部的 uptime 计算都要调它。缺这条声明时，凡是
 * 包含 lwipopts.h 的 .c 都会拿到一句 implicit declaration：
 *   · GCC ≤ 13：只是警告，能编过（这就是它一直没被发现的原因）
 *   · GCC ≥ 14：C99 起该行为本就该报错，14 起默认执行 —— 表现为
 *     lwIP 整片编译失败，报错行还落在 lwipopts.h 上，看不出是缺声明
 * 定义在 src/sys_arch.c。 */
u32_t sys_now(void);

#endif /* LWIP_ARCH_SYS_ARCH_H */
