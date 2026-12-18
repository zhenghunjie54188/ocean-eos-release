/*
 * hdf_irq.c —— 中断统一注册
 *
 * 存在理由（02 §2.7）：驱动要写 ISR，但注册机制各 OS 不同。
 * 这一层把它抹平，让驱动只写"处理函数"，不认识 FreeRTOS / Zephyr / 裸机。
 *
 * 本文件是 HDF 里唯一允许碰 OS/内核细节的地方（与 osal 的 *_from_isr 对接）。
 *
 * host（PC）行为：只登记与派发，不接真实中断。
 *   dispatch 会检查 enabled 标志，所以"禁用后不再派发"这类语义在 host 上也可测。
 */

#include <stddef.h>
#include <string.h>

#include "hdf_internal.h"

#define HDF_IRQ_MAX 16

typedef struct {
    hdf_irq_handler_t h;
    void             *arg;
    uint8_t           trigger;
    uint8_t           used;
    uint8_t           enabled;
} irq_slot_t;

static irq_slot_t g_irqs[HDF_IRQ_MAX];
static uint32_t   g_irq_count;

/* 统一优先级：取最大数值（最低优先级）。
   FreeRTOS 要求"会调 API 的中断"优先级不高于 configMAX_SYSCALL_INTERRUPT_PRIORITY，
   数值越大越低，所以给 0xF0 一定安全。要更实时就显式改这一处，别散在各驱动里。 */
#define HDF_IRQ_PRIORITY 0xF0u

/* ─────────────────────────── 硬件侧（仅 ARM）─────────────────────────── */

#if defined(__arm__) || defined(__ARM_ARCH)

#define NVIC_ISER (*(volatile uint32_t *)0xE000E100u)
#define NVIC_ICER (*(volatile uint32_t *)0xE000E180u)
#define NVIC_ISPR (*(volatile uint32_t *)0xE000E200u)
#define NVIC_IPR  ((volatile uint8_t *)0xE000E400u)

static void nvic_enable(uint16_t irq)
{
    NVIC_ISER = (1u << (irq & 0x1Fu));
}

static void nvic_disable(uint16_t irq)
{
    NVIC_ICER = (1u << (irq & 0x1Fu));
}

static void nvic_pending(uint16_t irq)
{
    NVIC_ISPR = (1u << (irq & 0x1Fu));
}

static void nvic_priority(uint16_t irq, uint8_t prio)
{
    NVIC_IPR[irq] = (uint8_t)(prio << 4);        /* 只实现高 4 位 */
}

#else   /* host：全部退化 */

static void nvic_enable(uint16_t irq)  { (void)irq; }
static void nvic_disable(uint16_t irq) { (void)irq; }
static void nvic_pending(uint16_t irq) { (void)irq; }
static void nvic_priority(uint16_t irq, uint8_t prio) { (void)irq; (void)prio; }

#endif

/* ─────────────────────────── 表操作 ─────────────────────────── */

static irq_slot_t *find(uint16_t irq)
{
    for (uint32_t i = 0; i < HDF_IRQ_MAX; i++)
        if (g_irqs[i].used && (uint16_t)i == irq) return &g_irqs[i];
    return NULL;
}

int hdf_irq_register(uint16_t irq, uint8_t trigger, hdf_irq_handler_t h, void *arg)
{
    if (h == NULL) return HDF_E_INVAL;
    if (irq >= HDF_IRQ_MAX) return HDF_E_UNSUP;

    drv_crit_key_t k = drv_crit_enter();

    if (g_irqs[irq].used) {
        drv_crit_exit(k);
        return HDF_E_STATE;                  /* 重复注册：几乎总是 bug，直接拒绝 */
    }

    g_irqs[irq].used    = 1;
    g_irqs[irq].h       = h;
    g_irqs[irq].arg     = arg;
    g_irqs[irq].trigger = trigger;
    g_irqs[irq].enabled = 0;
    g_irq_count++;

    drv_crit_exit(k);

    nvic_priority(irq, HDF_IRQ_PRIORITY);
    return HDF_OK;                           /* 注册不等于使能，见 hdf_irq_enable */
}

int hdf_irq_unregister(uint16_t irq)
{
    if (irq >= HDF_IRQ_MAX) return HDF_E_UNSUP;

    drv_crit_key_t k = drv_crit_enter();
    if (!g_irqs[irq].used) {
        drv_crit_exit(k);
        return HDF_E_NODEV;
    }
    nvic_disable(irq);
    memset(&g_irqs[irq], 0, sizeof(g_irqs[irq]));
    if (g_irq_count > 0) g_irq_count--;
    drv_crit_exit(k);
    return HDF_OK;
}

int hdf_irq_enable(uint16_t irq)
{
    if (irq >= HDF_IRQ_MAX) return HDF_E_UNSUP;

    irq_slot_t *s = find(irq);
    if (s == NULL) return HDF_E_NODEV;

    s->enabled = 1;
    nvic_enable(irq);
    return HDF_OK;
}

int hdf_irq_disable(uint16_t irq)
{
    if (irq >= HDF_IRQ_MAX) return HDF_E_UNSUP;

    irq_slot_t *s = find(irq);
    if (s == NULL) return HDF_E_NODEV;

    s->enabled = 0;
    nvic_disable(irq);
    return HDF_OK;
}

void hdf_irq_clear(uint16_t irq)
{
    if (irq >= HDF_IRQ_MAX) return;
    nvic_pending(irq);                       /* 写 ISPR 清挂起位 */
}

/*
 * hdf_irq_dispatch —— 由真实 ISR 调用（ARM 上由向量表里的入口转进来）。
 *
 * 约束（H5）：本函数在中断上下文执行，禁止阻塞。
 * host 上可以手动调用，用于验证派发逻辑与 enable/disable 语义。
 */
int hdf_irq_dispatch(uint16_t irq)
{
    if (irq >= HDF_IRQ_MAX) return HDF_E_UNSUP;

    irq_slot_t *s = &g_irqs[irq];
    if (!s->used) return HDF_E_NODEV;
    if (!s->enabled) return HDF_E_STATE;     /* 已禁用：不派发 */

    s->h(irq, s->arg);
    return HDF_OK;
}

uint32_t hdf_irq_count(void) { return g_irq_count; }

void hdf_irq_reset(void)
{
    drv_crit_key_t k = drv_crit_enter();
    memset(g_irqs, 0, sizeof(g_irqs));
    g_irq_count = 0;
    drv_crit_exit(k);
}
