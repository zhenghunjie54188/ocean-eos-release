/*
 * lwipopts.h —— lwIP 配置（V0.2 / W3）
 *
 * 这份文件就是 RAM 账本身：每一个 #define 都能对应到字节数。
 * 目标（立项报告 C'）：整机 RAM ≤ 76 KB（D-V2-9：56 KB 上调，按实测回调）。
 *
 * 取舍原则：
 *   1. 只开"回环收发 + 一个 TCP 连接"够用的功能，DHCP/DNS/mDNS/IPv6 全关
 *   2. 堆与 pbuf 池都给最小值，不够再加——加之前先用 size_budget 实测
 *   3. 不用 lwIP 自带的 mem_malloc 之外的分配器（MEM_LIBC_MALLOC=0），
 *      否则堆用量无法预算
 *
 * 估算（写在这里，交付报告要对账）：
 *   MEM_SIZE          4096   lwIP 堆
 *   pbuf 池           4×1528 ≈ 6.1 KB
 *   memp 池（PCB/段） ≈ 4 KB
 *   sys_arch 静态池   ≈ 4 KB（见 sys_arch.c 顶部）
 *   tcpip 线程栈      3072
 *   ─────────────────────────
 *   合计              ≈ 18 KB
 */

#ifndef LWIPOPTS_H
#define LWIPOPTS_H

/* ─────────── 内核模式 ───────────
 * NO_SYS=0：用 sys_arch 的线程/信号量/mbox，由 tcpip_thread 驱动协议栈。
 * SYS_LIGHTWEIGHT_PROT=1：保护值用 osal_crit（关中断），比互斥量便宜。 */
#define NO_SYS                      0
#define SYS_LIGHTWEIGHT_PROT        1
#define LWIP_TIMERS                 1
#define LWIP_TIMERS_CUSTOM          0

/* ─────────── 内存 ─────────── */
#define MEM_LIBC_MALLOC             0
#define MEMP_MEM_MALLOC             0
/* 对齐必须跟指针宽度走：lwIP 的 pbuf/结构体里含指针，memp 池按这个值切块。
 * 设成 4 而主机是 64 位时，池里的地址只有 4 字节对齐，
 * UBSan 会报 "member access within misaligned address for 'struct pbuf',
 * which requires 8 byte alignment"；x86 上只是慢，ARM64 上是硬件异常。
 * Cortex-M（32 位指针）走 4 那条，不浪费。 */
#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ >= 8)
#define MEM_ALIGNMENT               8
#else
#define MEM_ALIGNMENT               4
#endif
/* V0.3 W2 档 1：下面几个参数是**池**，直接吃 .bss，是 ARM 上最实的一块。
 * 用 #ifndef 守卫，让 CMake 的 -DEOS_LWIP_POOL=small 能覆盖（见 CMakeLists.txt），
 * 这样"裁剪前/后"是同一份源码的两次构建，delta 才可信。
 * 子选项（IPV6/DHCP/DNS/STATS）在 V0.2 就已经全关，不再重复列为档位。 */
#ifndef MEM_SIZE
#define MEM_SIZE                    4096
#endif
#define MEMP_OVERFLOW_CHECK         0
#define MEMP_SANITY_CHECK           0
#define MEM_USE_POOLS               0

#ifndef PBUF_POOL_SIZE
#define PBUF_POOL_SIZE              4
#endif
#define PBUF_POOL_BUFSIZE           1528
#define MEMP_NUM_PBUF               6

/* ─────────── 协议开关 ─────────── */
#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_ARP                    1
#define LWIP_ETHERNET               1
#define LWIP_ICMP                   1
#define LWIP_RAW                    0
#define LWIP_UDP                    1
#define LWIP_TCP                    1
#define LWIP_DHCP                   0
#define LWIP_AUTOIP                 0
#define LWIP_DNS                    0
#define LWIP_SNMP                   0
#define LWIP_MDNS_RESPONDER         0
#define LWIP_IGMP                   0

/* ─────────── API ─────────── */
#define LWIP_NETCONN                1
#define LWIP_SOCKET                 1
#define LWIP_SOCKET_POLL            0
#define LWIP_NETIF_API              0
#define LWIP_COMPAT_SOCKETS         0        /* 用 lwip/sockets.h 原生名，不装成 POSIX */
#define LWIP_POSIX_SOCKETS_IO_NAMES 0
#define LWIP_SOCKET_OFFSET          0

/* ─────────── 网卡与回环 ───────────
 * 回环是 W3 的验证手段：不依赖真实网卡、不需要 root 建 tap，
 * 协议栈路径（ip → tcp → pbuf）完整走一遍。
 * MULTITHREADING=1 让 loopif 通过 tcpip_callback 把包交回协议栈线程，
 * 省掉"应用层必须周期调 netif_poll"的隐式约定。 */
#define LWIP_NETIF_LOOPBACK         1
#define LWIP_HAVE_LOOPIF            1
#define LWIP_NETIF_LOOPBACK_MULTITHREADING 1
#define LWIP_LOOPBACK_MAX_PBUFS     8
#define LWIP_NETIF_TX_SINGLE_PBUF   1
#define LWIP_NETIF_HOSTNAME         0
#define LWIP_NETIF_STATUS_CALLBACK  0
#define LWIP_NETIF_LINK_CALLBACK    0
#define LWIP_NETIF_REMOVE_CALLBACK  0

/* ─────────── TCP 参数（按最小可用配置）─────────── */
#define TCP_MSS                     536
#ifndef TCP_WND
#define TCP_WND                     (2 * TCP_MSS)
#endif
#ifndef TCP_SND_BUF
#define TCP_SND_BUF                 (2 * TCP_MSS)
#endif
#define TCP_SND_QUEUELEN            ((4 * TCP_SND_BUF + TCP_MSS - 1) / TCP_MSS)
#define TCP_LISTEN_BACKLOG          1
#define TCP_OVERSIZE                TCP_MSS

#define MEMP_NUM_TCP_PCB            4
#define MEMP_NUM_TCP_PCB_LISTEN     2
#ifndef MEMP_NUM_TCP_SEG
#define MEMP_NUM_TCP_SEG            12
#endif
#define MEMP_NUM_UDP_PCB            2
/* 4 个不够：一个 TCP 用例要 listener + accepted + client 三个 netconn，
   两个用例串联就耗尽。测试里 CHECK 失败会提前 return、句柄来不及关，
   池子一小就表现为"后面的用例连 socket 都建不出来"，把真因盖住。 */
#define MEMP_NUM_NETCONN            8
#define MEMP_NUM_SYS_TIMEOUT        (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 1)

/* ─────────── socket 行为 ─────────── */
/* errno：用 libc 的，不让 lwIP 自带。
 *
 * 曾经写成 LWIP_PROVIDE_ERRNO=1（lwIP 自带一套常量 + 一个全局 int errno），
 * Linux 上编译能过，**链接期**才炸：
 *   "errno: TLS definition in libc.so.6 section .tbss mismatches
 *    non-TLS reference in libeos_lwip.a(sockets.c.o)"
 * glibc 的 errno 是线程局部变量，lwIP 的全局变量与它同名但存储类不同。
 *
 * 用系统 <errno.h> 还顺带解决多任务问题：TLS 的 errno 天然每线程一份，
 * 而全局变量会被别的任务踩掉（net_lwip.c 里"不看 errno 看 SO_ERROR"
 * 的取舍正是为了避免依赖它）。 */
#define LWIP_ERRNO_STDINCLUDE       1

/* struct timeval 由谁提供：
 *   本工程三个目标（native/freertos_posix 的 glibc、freertos 的 newlib）都带
 *   <sys/time.h> 里的 timeval，lwIP 再定义一份就是 "redefinition of struct timeval"。
 *   注意：不能按"是不是 linux"判断——freertos 目标用 newlib，它的 <sys/types.h>
 *   → <sys/select.h> → <sys/_timeval.h> 同样会带出 timeval。V0.3 首轮 ARM 构建
 *   正是栽在这里（原来 else 分支设成 1，ARM 上两份定义撞了）。
 *   统一交给系统提供，cc.h 里无条件下包含 <sys/time.h>。
 *   将来若出现真·无 libc 的裸机目标，再把这个开关按目标分开。 */
#define LWIP_TIMEVAL_PRIVATE        0

/* 允许地址/端口复用：测试里连续两次 bind 同一端口（第二个用例）时必需，
   真实设备"重启后立刻重连"也依赖它。 */
#define LWIP_SO_REUSE               1
#define SO_REUSE                    1

#define LWIP_SO_RCVTIMEO            1
#define LWIP_SO_SNDTIMEO            1
#define LWIP_SO_RCVBUF              0
#define LWIP_TCP_KEEPALIVE          0

/* ─────────── 线程与 mbox 尺寸 ───────────
 * 优先级用数值而非 OSAL_PRIO_MAX：本文件会被 lwIP 头包含，
 * 那时 osal.h 还没进来，引用它的宏会炸。
 * 12 = OSAL_PRIO_MAX(16) - 4，属"高于普通任务、低于控制类任务"。 */
#define TCPIP_THREAD_NAME           "lwip"
#define TCPIP_THREAD_STACKSIZE      3072
#define TCPIP_THREAD_PRIO           12
#define TCPIP_MBOX_SIZE             8
#define DEFAULT_UDP_RECVMBOX_SIZE   4
#define DEFAULT_TCP_RECVMBOX_SIZE   8
#define DEFAULT_ACCEPTMBOX_SIZE     4

/* ─────────── 统计与调试 ─────────── */
#define LWIP_STATS                  0
#define LWIP_STATS_DISPLAY          0
/* 默认关调试。需要排查协议栈问题时临时把 LWIP_DEBUG 置 1，
 * 并打开对应模块的 *_DEBUG（IP_DEBUG 会打印 "No route to a.b.c.d"，
 * 那次就是靠它发现地址被写成 1.0.0.127 的）。 */
#define LWIP_DEBUG                  0
#define LWIP_ERRORS_ARE_FATAL       0
#define LWIP_ASSERT_CORE_LOCKED()   do { } while (0)

/* 随机数：只用它挑初始序号，不用于安全。用 sys_now() 而不是 osal_time_us()——
 * 本文件在 lwIP 头链里被包含（lwip/opt.h 第 51 行），那时 osal.h 还没进来。
 *
 * 为什么这里必须自带 sys_now 的声明：
 *   当前 vendor 的 lwip/sys.h 里没有它的原型，而 lwIP 内核文件（tcp.c / udp.c）
 *   只 include lwip/opt.h → lwipopts.h，**不 include arch/sys_arch.h**（那是
 *   port 的私有头）。所以声明唯一能落地的地方就是这里。
 *   缺了它时，凡是包含本文件的 .c 都会拿到 implicit declaration：
 *     · GCC ≤ 13：只是警告（这就是它长期没被发现的原因）
 *     · GCC ≥ 14：C99 起本就该报错，14 起默认执行 → lwIP 整片编译失败，
 *       报错行落在下面这行宏上，完全看不出是"缺声明"
 *   定义在 src/sys_arch.c。
 *
 * 这里用 uint32_t 而不是 u32_t：本文件在 opt.h 顶部被包含，那时 arch.h 还没
 * 进来，u32_t 尚不存在。两者是同一个类型（lwip/arch.h: typedef uint32_t u32_t）。 */
#include <stdint.h>
uint32_t sys_now(void);

#define LWIP_RAND()                 ((u32_t)(sys_now() & 0x7FFFFFFFu))

#endif /* LWIPOPTS_H */
