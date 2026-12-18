/*
 * backtrace.c —— 返回地址链回溯
 *
 * 两条路径，按目标分：
 *   - ARM（Cortex-M，__arm__）：扫栈。ARM GCC 的 fp(r7) 不指向 frame record
 *     （它指向 locals 中间，saved fp/lr 相对 fp 的偏移随函数而异，见 2026-12-05
 *     反汇编 fnd_boot_summary：saved fp 在 fp+44、saved lr 在 fp+48），所以
 *     x86-64 那种「[fp]=上帧 fp、[fp+4]=返回地址」的 fp 链在 ARM 上走不通。
 *     改成从当前 fp 向上扫到栈顶，找「像返回地址」的值：Thumb 返回地址 bit0=1，
 *     且落在 flash 代码区 [FLASH_BASE, _etext]。
 *   - 其他（x86-64/native）：fp 链。x86-64 SysV 有标准 frame record，手动遍历
 *     [fp]=上帧 fp、[fp+8]=返回地址 可靠。
 *
 * 扫栈是启发式：可能混入栈上恰好满足条件的数据（指针低字节为 1、残留的代码
 * 地址），仅诊断用途、不作精确栈回溯。每一步都有基本合理性检查，宁可少抓
 * 也不在故障现场引发二次 HardFault。
 */

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include "backtrace.h"

#if defined(__GNUC__) || defined(__clang__)
#define EOS_HAS_FP_WALK 1
#else
#define EOS_HAS_FP_WALK 0
#endif

/* STM32F4 系列 flash 基址（代码段起点）；配合链接脚本的 _etext 构成代码区范围 */
#define EOS_FLASH_BASE 0x08000000u

uint32_t eos_backtrace_capture(uint32_t *frames, uint32_t max)
{
    if (frames == NULL || max == 0u) return 0u;

#if defined(__arm__) || defined(__thumb__)
    /* ── ARM：扫栈（fp 链不可用，见文件头）── */
    extern uintptr_t _etext;    /* 链接脚本符号：text 结束地址 */
    extern uintptr_t _estack;   /* 链接脚本符号：栈顶（RAM 末尾） */

    uintptr_t lo = (uintptr_t)__builtin_frame_address(0);
    uintptr_t hi = (uintptr_t)&_estack;
    uintptr_t text_end = (uintptr_t)&_etext;
    uint32_t  n = 0u;

    /* 向上扫栈：只读 4 字节对齐的字，且必须严格 < 栈顶（不越界） */
    for (uintptr_t p = (lo + 3u) & ~3u; p + 4u <= hi && n < max; p += 4u) {
        uint32_t v = *(volatile uint32_t *)p;
        if ((v & 1u) == 0u) continue;                    /* 非 Thumb 返回地址 */
        if (v < EOS_FLASH_BASE || v >= text_end) continue; /* 不在代码区 */
        if (n > 0u && v == frames[n - 1u]) continue;       /* 连续重复去重 */
        frames[n++] = v;
    }
    return n;

#elif defined(__XTENSA__)
    /* ── Xtensa（ESP32-S3）：窗口化 ABI + 帧布局与 x86/ARM 都不同，
     * 按 x86 的 [fp]/[fp+4] 链走会在故障现场引发二次异常，故不照搬。
     * 改成端口内**保守扫栈**（V0.9 / V9-3）：收 a0（当前返回地址）+ 从 a1 起
     * 扫 1 KB 栈，落入 ESP32-S3 代码映射区（IRAM/IROM）的 32 位字。
     *   - Xtensa 指令 16/24 位，返回地址不保证 4 字节对齐 → 不再按 4 对齐过滤
     *     （实机首测 512 B + 4 对齐只抓到 2 层，放宽后覆盖窗口/浮点帧）；
     *   - 只做 32 位读、不解引用、不越出扫描上界 → 故障现场不会二次异常；
     *   - 全量去重（a0 与栈上同一地址只留一份）。
     * 这是启发式（诊断用途，允许混入数据）；判据 V9-3 只要求启动自检 depth ≥ 3。
     * 已知局限：非精确回溯（Espressif esp_backtrace 需 IDF 私有帧解析，本层为纯 C 契约）。 ── */
    uintptr_t sp;
    uintptr_t a0;
    __asm__ volatile ("mov %0, a1" : "=r"(sp));
    __asm__ volatile ("mov %0, a0" : "=r"(a0));
    if (sp == 0u) return 0u;
    sp &= ~(uintptr_t)0x3u;                                   /* 对齐后再扫 */

    uint32_t n = 0u;
    uint32_t r0 = (uint32_t)a0;
    if ((r0 >= 0x40370000u && r0 < 0x403E0000u) ||
        (r0 >= 0x42000000u && r0 < 0x44000000u)) {
        frames[n++] = r0;
    }

    /* 扫描上界：1 KB（启动自检调用链在 main 栈上；固定上限不扫整栈） */
    uintptr_t hi = sp + 1024u;
    for (uintptr_t p = sp; p + 4u <= hi && n < max; p += 4u) {
        uint32_t v = *(volatile uint32_t *)p;
        /* ESP32-S3 映射（IDF memory_layout）：IRAM 0x4037_0000..0x403D_FFFF，
           IROM(DROM) 0x4200_0000 起 */
        if (!((v >= 0x40370000u && v < 0x403E0000u) ||
              (v >= 0x42000000u && v < 0x44000000u))) continue;
        uint32_t dup = 0u;
        for (uint32_t k = 0u; k < n; k++) {
            if (frames[k] == v) { dup = 1u; break; }
        }
        if (dup) continue;
        frames[n++] = v;
    }
    return n;

#elif EOS_HAS_FP_WALK
    /* ── x86-64 / native：fp 链 ── */
    uintptr_t fp = (uintptr_t)__builtin_frame_address(0);
    uint32_t  n = 0u;

    while (n < max && fp != 0u) {
        if ((fp & 0x3u) != 0u) break;                 /* 未对齐 → 链已坏 */

        /* x86-64 SysV：[rbp] = 上一帧 rbp，[rbp+8] = 返回地址 */
        uintptr_t next = *(const uintptr_t *)fp;
        uintptr_t ra   = *(const uintptr_t *)(fp + sizeof(uintptr_t));

        frames[n++] = (uint32_t)ra;                   /* 截断到 32 位：诊断用途足够 */

        if (next <= fp) break;                        /* 必须递增，否则是环 */
        fp = next;
    }
    return n;

#else
    (void)frames; (void)max;
    return 0u;
#endif
}

/*
 * 扫栈兜底（V0.6 / W2）：fp 链损坏或不可用时（HardFault 现场、ARM），在已知栈
 * 区间内找"像返回地址"的值。刻意写得保守：只收 4 字节对齐、非零、单调递增的值，
 * 不尝试判断是否真落在代码段 —— 那需要链接脚本给出 text 边界，且会漏掉合法的
 * Thumb 地址（bit0 置 1）。误报可接受：这是诊断，不是恢复。
 */
uint32_t eos_backtrace_capture_scan(uint32_t *frames, uint32_t max,
                                    const uint32_t *stack_lo, const uint32_t *stack_hi)
{
    if (frames == NULL || max == 0u || stack_lo == NULL || stack_hi == NULL) return 0u;
    if (stack_lo >= stack_hi) return 0u;

    uint32_t n = 0u;
    for (const uint32_t *p = stack_lo; p < stack_hi && n < max; p++) {
        uint32_t v = *p;
        if (v == 0u) continue;                 /* 未初始化的栈内存 */
        if ((v & 0x3u) != 0u) {                /* 允许 Thumb 地址（bit0=1），否则需对齐 */
            if ((v & 0x1u) == 0u) continue;    /* 既非 4 对齐也非 Thumb → 丢弃 */
        }
        if (n > 0u && v <= frames[n - 1u]) continue;   /* 单调递增，去重 */
        frames[n++] = v;
    }
    return n;
}

/* ── KAL 诊断契约的落地（kal_diag.h）──
 *
 * 只做转发，不改原实现：eos_* 仍给 kernel 内部与单测用，osal_* 给系统服务层用。
 * 两套名字并存是有意的——上层只认 osal_*，内部沿用 eos_*，改名会牵动 tests/kernel。 */
uint32_t osal_backtrace_capture(uint32_t *frames, uint32_t max)
{
    return eos_backtrace_capture(frames, max);
}

uint32_t osal_backtrace_scan(uint32_t *frames, uint32_t max,
                             const uint32_t *stack_lo, const uint32_t *stack_hi)
{
    return eos_backtrace_capture_scan(frames, max, stack_lo, stack_hi);
}
