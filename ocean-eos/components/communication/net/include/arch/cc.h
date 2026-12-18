/*
 * arch/cc.h —— 编译器/平台抽象（lwIP 要求）
 *
 * 只放 lwIP 编译期需要的东西：字节序、结构体打包、诊断与断言。
 * **不要**在这里 include osal.h：lwIP 的 .c 会被单独编译成库，
 * 让它依赖 OSAL 头会把"lwIP 可以独立构建"这条退路堵死。
 * 真正需要 OS 能力的地方在 sys_arch.c，那里才 include osal.h。
 */

#ifndef LWIP_ARCH_CC_H
#define LWIP_ARCH_CC_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* 全部目标都带 <sys/time.h>（glibc 与 newlib 都有），lwIP 用系统的 timeval
   （lwipopts.h 里 LWIP_TIMEVAL_PRIVATE=0）。这里显式带进来，
   不依赖 <sys/types.h> 恰好被谁先包含。 */
#include <sys/time.h>

/* ─── 字节序：本工程所有目标（x86_64 / Cortex-M4）都是小端 ─── */
#ifndef LITTLE_ENDIAN
#define LITTLE_ENDIAN 1234
#endif
#ifndef BIG_ENDIAN
#define BIG_ENDIAN 4321
#endif
#ifndef BYTE_ORDER
#define BYTE_ORDER LITTLE_ENDIAN
#endif

/* ─── 结构体打包：全部目标都是 GCC ─── */
#define PACK_STRUCT_STRUCT  __attribute__((packed))
#define PACK_STRUCT_BEGIN
#define PACK_STRUCT_END
#define PACK_STRUCT_FIELD(x) x

/* ─── 诊断与断言 ───
 * 断言用 abort() 而不是死循环：单测里能直接看到栈，现场也能被看门狗接住。
 * LWIP_ERRORS_ARE_FATAL=0（见 lwipopts.h），所以 LWIP_ERROR 不会走到这里；
 * 只有内部一致性断言（LWIP_ASSERT）会。 */
/* 全部走 stderr：stdout 是行缓冲/全缓冲的，abort 时缓冲内容直接丢，
 * 断言原因就跟着一起没了（踩过一次，只能看见 "Subprocess aborted"）。 */
/* x 是 ("fmt", args) 形式，只能用 `printf x` 展开；随即 flush，
 * 否则 abort 时缓冲里的内容会丢。 */
#define LWIP_PLATFORM_DIAG(x)   do { printf x; fflush(stdout); } while (0)
/* 带文件与行号：lwIP 的断言消息（如 "state!"）在多处重复出现，
 * 没有行号就只能靠猜是哪一个（这个坑踩了一次）。 */
#define LWIP_PLATFORM_ASSERT(x) do {                                          \
        fprintf(stderr, "\nlwip assert: %s  @ %s:%d\n", (x), __FILE__, __LINE__); \
        fflush(stderr);                                                        \
        abort();                                                               \
    } while (0)

/* 用编译器内建字节交换，不生成函数调用 */
#define LWIP_PLATFORM_BYTESWAP 1
#define LWIP_PLATFORM_HTONS(x) ((uint16_t)((((x) & 0x00FFu) << 8) | (((x) & 0xFF00u) >> 8)))
#define LWIP_PLATFORM_HTONL(x) ((uint32_t)((((x) & 0x000000FFu) << 24) | \
                                           (((x) & 0x0000FF00u) << 8)  | \
                                           (((x) & 0x00FF0000u) >> 8)  | \
                                           (((x) & 0xFF000000u) >> 24)))

/* 打印 64 位与指针（lwIP 的部分调试格式串会用到） */
#define U16_F "hu"
#define S16_F "hd"
#define X16_F "hx"
#define U32_F "u"
#define S32_F "d"
#define X32_F "x"
#define SZT_F "zu"

#endif /* LWIP_ARCH_CC_H */
