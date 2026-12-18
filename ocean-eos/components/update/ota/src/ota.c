/*
 * ota.c —— A/B 双槽升级 + 试运行 + 回滚
 *
 * 槽布局（每槽 16 KB，与 host_flash_ll.c 顶部的分区表一致）：
 *   [0..31]   槽头：magic(4) | version(4) | size(4) | crc(4) | state(4) | pad
 *   [32..]    镜像
 *
 * 元数据区（48K 起，独占一页）：
 *   magic(4) | pending_slot(4) | attempts(4) | crc(4)
 *
 * 写入顺序（每一步掉电都不会毁掉活动槽）：
 *   begin   擦非活动槽 → 该槽头变全 1（EMPTY），活动槽完全不受影响
 *   write   顺序写镜像数据
 *   finish  回读校验 CRC → 写槽头(PENDING) → 写元数据(pending=该槽, attempts=0)
 *   boot    见 ota.h 的状态机
 *
 * 为什么 finish 要回读校验：
 *   NOR 写失败可能不报错（擦除不彻底、位翻转）。只信"写函数返回 0"
 *   等于把升级成功建立在驱动没 bug 的假设上，而回滚机制的存在说明我们不这么假设。
 */

#include <stddef.h>
#include <string.h>

#include "ota.h"

#include "hdf_types.h"
#include "hdf_system_if.h"
#include "flash_if.h"     /* flash_ops_t / HDF_IFACE_FLASH */
#include "version.h"      /* HDF_ABI_FLASH 等 ABI 数值 */
   /* 装配期契约：按角色取 flash 设备 */
#include "samgr.h"

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
static const ota_svc_t g_ota_svc = {
    .init        = ota_init,
    .boot        = ota_boot,
    .active_slot = ota_active_slot,
    .reset       = ota_reset,
};

static uint8_t g_ota_svc_inited;

int ota_init(void);

static int ota_svc_on_start(void *ctx)
{
    (void)ctx;
    if (g_ota_svc_inited) return FND_OK;
    int rc = ota_init();
    /* OTA_E_NOSLOT = 尚无活动槽：组件已挂载可用（可写新槽），不算启动失败 */
    if (rc != OTA_OK && rc != OTA_E_NOSLOT) return FND_E_STATE;
    g_ota_svc_inited = 1u;
    return FND_OK;
}

static const samgr_ops_t g_ota_svc_ops = { ota_svc_on_start, NULL, NULL };

static const samgr_sa_desc_t g_ota_svc_desc = {
    .id         = SA_ID_OTA,
    .deps       = (const samgr_id_t[]){ SA_ID_DEVMGR, 0 },  /* 写分区走 flash 设备 */
    .name       = "ota",
    .iface_type = OTA_SVC_IFACE,
    .stage      = (uint8_t)SAMGR_STAGE_READY,
    .flags      = (uint8_t)SA_F_AUTO,   /* V0.9 D-7：迁 AUTO 编排 */
    .ops        = &g_ota_svc_ops,
    .iface      = &g_ota_svc,
};

int ota_register(void)
{
    int rc = samgr_register(&g_ota_svc_desc);
    return (rc == FND_OK || rc == FND_E_STATE) ? FND_OK : rc;
}

#define SLOT_MAGIC   0x41544F31u       /* '1','O','T','A' 反序 */
#define META_MAGIC   0x4154454Du       /* 'M','E','T','A' 反序 */
/*
 * 状态值必须满足"只能 1→0"：NOR 写之前不擦除，只能把位从 1 清成 0。
 * 所以 CONFIRMED 不是随便一个数，而是 PENDING 的按位子集：
 *   0x5A5A5A5A & 0x5A5A5A50 == 0x5A5A5A50
 * 这样 confirm 只改槽头 32 字节即可，不必擦掉整个槽（擦了就丢镜像）。
 * 这条约束是踩过的坑：最初用 0x12345678 做 CONFIRMED，confirm 直接返回 E_IO。
 */
#define ST_EMPTY     0xFFFFFFFFu
#define ST_PENDING   0x5A5A5A5Au
#define ST_CONFIRMED 0x5A5A5A50u
#define SLOT_NONE    0xFFFFFFFFu

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t crc;
    uint32_t state;
} slot_hdr_t;

typedef struct {
    uint32_t magic;
    uint32_t pending;
    uint32_t attempts;
    uint32_t crc;
} ota_meta_t;

static slot_hdr_t g_slot[2];
static uint32_t   g_active = SLOT_NONE;
static int        g_mounted;

static int      g_writing;
static uint32_t g_wr_slot;
static uint32_t g_wr_version;
static uint32_t g_wr_size;
static uint32_t g_wr_written;
static uint32_t g_wr_crc;          /* 未取反的累计值 */

static hdf_device_t       g_dev;
static const flash_ops_t *g_flash;

/* ─────────────────────────── 工具 ─────────────────────────── */

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* 增量 CRC32：crc 传入 0xFFFFFFFF 起算，返回时再取反 */
static uint32_t crc_step(uint32_t crc, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    return crc;
}

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    return crc_step(0xFFFFFFFFu, p, n) ^ 0xFFFFFFFFu;
}

static uint32_t slot_base(uint32_t slot)
{
    return (slot == OTA_SLOT_A) ? OTA_SLOT_A_BASE : OTA_SLOT_B_BASE;
}

static uint32_t other_slot(uint32_t slot)
{
    return (slot == OTA_SLOT_A) ? OTA_SLOT_B : OTA_SLOT_A;
}

/* ─────────────────────────── 后端 ─────────────────────────── */

static int bind_flash(void)
{
    if (g_flash != NULL) return OTA_OK;

    g_dev = hdf_device_get_role("storage.main");
    if (g_dev == NULL) return OTA_E_NODEV;

    g_flash = HDF_SERVICE_GET(g_dev, HDF_IFACE_FLASH, 1, 1, flash_ops_t);
    if (g_flash == NULL || g_flash->read == NULL || g_flash->write == NULL ||
        g_flash->erase == NULL)
        return OTA_E_NODEV;
    return OTA_OK;
}

static int fl_read(uint32_t off, void *buf, size_t len)
{
    return (g_flash->read(g_dev, off, buf, len) == HDF_OK) ? OTA_OK : OTA_E_IO;
}

static int fl_write(uint32_t off, const void *buf, size_t len)
{
    return (g_flash->write(g_dev, off, buf, len) == HDF_OK) ? OTA_OK : OTA_E_IO;
}

static int fl_erase(uint32_t off, size_t len)
{
    uint32_t esz = (g_flash->erase_size != NULL) ? g_flash->erase_size(g_dev) : 4096u;
    if (esz == 0u) esz = 4096u;

    for (size_t done = 0; done < len; done += esz) {
        if (g_flash->erase(g_dev, off + (uint32_t)done, esz) != HDF_OK) return OTA_E_IO;
    }
    return OTA_OK;
}

/* ─────────────────────────── 槽头 / 元数据 ─────────────────────────── */

static int slot_hdr_read(uint32_t slot, slot_hdr_t *h)
{
    uint8_t raw[32];
    int rc = fl_read(slot_base(slot), raw, sizeof(raw));
    if (rc != OTA_OK) return rc;

    h->magic   = rd_u32(&raw[0]);
    h->version = rd_u32(&raw[4]);
    h->size    = rd_u32(&raw[8]);
    h->crc     = rd_u32(&raw[12]);
    h->state   = rd_u32(&raw[16]);

    if (h->magic != SLOT_MAGIC) return OTA_E_STATE;
    if (h->size > OTA_MAX_IMAGE) return OTA_E_STATE;
    return OTA_OK;
}

static int slot_hdr_write(uint32_t slot, const slot_hdr_t *h)
{
    uint8_t raw[32];
    memset(raw, 0xFF, sizeof(raw));
    wr_u32(&raw[0], h->magic);
    wr_u32(&raw[4], h->version);
    wr_u32(&raw[8], h->size);
    wr_u32(&raw[12], h->crc);
    wr_u32(&raw[16], h->state);
    return fl_write(slot_base(slot), raw, sizeof(raw));
}

static int meta_read(ota_meta_t *m)
{
    uint8_t raw[16];
    int rc = fl_read(OTA_META_BASE, raw, sizeof(raw));
    if (rc != OTA_OK) return rc;

    m->magic    = rd_u32(&raw[0]);
    m->pending  = rd_u32(&raw[4]);
    m->attempts = rd_u32(&raw[8]);
    m->crc      = rd_u32(&raw[12]);

    if (m->magic != META_MAGIC) return OTA_E_STATE;
    if (crc32_of(raw, 12) != m->crc) return OTA_E_CRC;
    return OTA_OK;
}

static int meta_write(uint32_t pending, uint32_t attempts)
{
    uint8_t raw[16];
    wr_u32(&raw[0], META_MAGIC);
    wr_u32(&raw[4], pending);
    wr_u32(&raw[8], attempts);
    wr_u32(&raw[12], crc32_of(raw, 12));

    int rc = fl_erase(OTA_META_BASE, 4096u);
    if (rc != OTA_OK) return rc;
    return fl_write(OTA_META_BASE, raw, sizeof(raw));
}

/* ─────────────────────────── 生命周期 ─────────────────────────── */

void ota_reset(void)
{
    memset(g_slot, 0, sizeof(g_slot));
    g_active  = SLOT_NONE;
    g_mounted = 0;
    g_writing = 0;
    g_dev     = NULL;
    g_flash   = NULL;
    g_wr_written = 0;
}

int ota_init(void)
{
    int rc = bind_flash();
    if (rc != OTA_OK) return rc;

    g_writing = 0;
    g_active  = SLOT_NONE;

    for (uint32_t s = 0; s < 2u; s++) {
        memset(&g_slot[s], 0, sizeof(g_slot[s]));
        if (slot_hdr_read(s, &g_slot[s]) != OTA_OK) {
            g_slot[s].magic = 0;         /* 视为空槽 */
            g_slot[s].state = ST_EMPTY;
        }
    }

    /* 活动槽：CONFIRMED 优先、版本高者优先；没有就留空 */
    for (uint32_t s = 0; s < 2u; s++) {
        if (g_slot[s].state != ST_CONFIRMED) continue;
        if (g_active == SLOT_NONE || g_slot[s].version > g_slot[g_active].version)
            g_active = s;
    }

    g_mounted = 1;
    /* V0.9 D-7：编排路径由 run_stage→on_start 负责；直接调 init 保持“init 后即 READY”
       （register_ready，不遍历 deps；单测/组件直调未走完整启动序列时与 V0.8 一致） */
    g_ota_svc_inited = 1u;
    (void)samgr_register_ready(&g_ota_svc_desc);
    return (g_active == SLOT_NONE) ? OTA_E_NOSLOT : OTA_OK;
}

int ota_boot(void)
{
    if (!g_mounted) return OTA_BOOT_ACTIVE;

    ota_meta_t m;
    int has_meta = (meta_read(&m) == OTA_OK);

    if (has_meta && m.pending < 2u) {
        uint32_t p = m.pending;

        /* 槽头已被作废或不是 PENDING → 元数据过期，清掉即可 */
        if (g_slot[p].state != ST_PENDING) {
            (void)meta_write(SLOT_NONE, 0);
        } else if (m.attempts >= 1u) {
            /* 上次试运行没被确认就重启了 → 判失败，作废该槽。
               作废要擦整槽：PENDING→EMPTY 需要把 0 改回 1，NOR 上只能靠擦除。 */
            (void)fl_erase(slot_base(p), OTA_SLOT_SIZE);
            g_slot[p].state = ST_EMPTY;
            g_slot[p].magic = 0;
            (void)meta_write(SLOT_NONE, 0);

            g_active = other_slot(p);
            if (g_slot[g_active].state != ST_CONFIRMED) g_active = SLOT_NONE;
            return OTA_BOOT_ROLLBACK;
        } else {
            /* 首次尝试：计入一次，交给上层试运行 */
            (void)meta_write(p, m.attempts + 1u);
            g_active = p;
            return OTA_BOOT_TRIAL;
        }
    }

    return OTA_BOOT_ACTIVE;
}

int ota_confirm(void)
{
    if (!g_mounted) return OTA_E_STATE;

    ota_meta_t m;
    if (meta_read(&m) == OTA_OK && m.pending < 2u) {
        uint32_t p = m.pending;
        if (g_slot[p].state == ST_PENDING) {
            g_slot[p].state = ST_CONFIRMED;
            if (slot_hdr_write(p, &g_slot[p]) != OTA_OK) return OTA_E_IO;
        }
        (void)meta_write(SLOT_NONE, 0);
        g_active = p;
        return OTA_OK;
    }

    /* 没有待确认项：把当前活动槽标成 CONFIRMED（幂等） */
    if (g_active < 2u) {
        g_slot[g_active].state = ST_CONFIRMED;
        return slot_hdr_write(g_active, &g_slot[g_active]);
    }
    return OTA_E_STATE;
}

/* ─────────────────────────── 升级 ─────────────────────────── */

int ota_begin(uint32_t version, uint32_t image_size)
{
    if (!g_mounted) return OTA_E_STATE;
    if (image_size == 0u || image_size > OTA_MAX_IMAGE) return OTA_E_NOSPACE;
    if (version == 0u) return OTA_E_ARG;

    uint32_t target = (g_active < 2u) ? other_slot(g_active) : OTA_SLOT_A;

    /* 版本必须递增，否则"升级"会变成"降级"，回滚判定会失效 */
    if (g_active < 2u && g_slot[g_active].state == ST_CONFIRMED &&
        version <= g_slot[g_active].version)
        return OTA_E_STATE;

    int rc = fl_erase(slot_base(target), OTA_SLOT_SIZE);
    if (rc != OTA_OK) return rc;

    g_writing    = 1;
    g_wr_slot    = target;
    g_wr_version = version;
    g_wr_size    = image_size;
    g_wr_written = 0;
    g_wr_crc     = 0xFFFFFFFFu;
    return OTA_OK;
}

int ota_write(const void *buf, size_t len)
{
    if (!g_writing) return OTA_E_STATE;
    if (buf == NULL && len > 0) return OTA_E_ARG;
    if (g_wr_written + len > g_wr_size) return OTA_E_NOSPACE;

    if (len == 0) return OTA_OK;

    int rc = fl_write(slot_base(g_wr_slot) + OTA_SLOT_HDR + g_wr_written, buf, len);
    if (rc != OTA_OK) return rc;

    g_wr_crc = crc_step(g_wr_crc, (const uint8_t *)buf, len);
    g_wr_written += (uint32_t)len;
    return OTA_OK;
}

int ota_finish(void)
{
    if (!g_writing) return OTA_E_STATE;
    if (g_wr_written != g_wr_size) return OTA_E_STATE;

    uint32_t crc = g_wr_crc ^ 0xFFFFFFFFu;

    /* 回读校验：只信"写成功"不够，NOR 静默失败很常见 */
    uint8_t chunk[64];
    uint32_t calc = 0xFFFFFFFFu;
    for (uint32_t off = 0; off < g_wr_size; ) {
        size_t n = g_wr_size - off;
        if (n > sizeof(chunk)) n = sizeof(chunk);
        int rc = fl_read(slot_base(g_wr_slot) + OTA_SLOT_HDR + off, chunk, n);
        if (rc != OTA_OK) return rc;
        calc = crc_step(calc, chunk, n);
        off += (uint32_t)n;
    }
    if ((calc ^ 0xFFFFFFFFu) != crc) return OTA_E_CRC;

    slot_hdr_t h;
    h.magic   = SLOT_MAGIC;
    h.version = g_wr_version;
    h.size    = g_wr_size;
    h.crc     = crc;
    h.state   = ST_PENDING;

    int rc = slot_hdr_write(g_wr_slot, &h);
    if (rc != OTA_OK) return rc;

    g_slot[g_wr_slot] = h;

    /* 最后一步才登记待试运行：前面任何一步掉电，活动槽都还是旧的 */
    rc = meta_write(g_wr_slot, 0);
    if (rc != OTA_OK) return rc;

    g_writing = 0;
    return OTA_OK;
}

int ota_upgrade_from_source(ota_source_fn src, void *ctx, uint32_t version,
                            uint32_t image_size)
{
    if (src == NULL) return OTA_E_ARG;

    int rc = ota_begin(version, image_size);
    if (rc != OTA_OK) return rc;

    uint8_t buf[64];
    uint32_t off = 0;
    while (off < image_size) {
        size_t n = image_size - off;
        if (n > sizeof(buf)) n = sizeof(buf);

        int got = src(ctx, off, buf, n);
        if (got <= 0 || (size_t)got != n) return OTA_E_IO;

        rc = ota_write(buf, n);
        if (rc != OTA_OK) return rc;
        off += (uint32_t)n;
    }

    return ota_finish();
}

/* ─────────────────────────── 查询 ─────────────────────────── */

int ota_active_slot(void)
{
    return (g_active < 2u) ? (int)g_active : -1;
}

uint32_t ota_version(void)
{
    return (g_active < 2u) ? g_slot[g_active].version : 0u;
}

uint32_t ota_image_size(void)
{
    return (g_active < 2u) ? g_slot[g_active].size : 0u;
}

int ota_read(void *buf, size_t len, uint32_t off)
{
    if (g_active >= 2u) return OTA_E_STATE;
    if (buf == NULL && len > 0) return OTA_E_ARG;
    if (off > g_slot[g_active].size) return OTA_E_ARG;
    if (off + len > g_slot[g_active].size) return OTA_E_ARG;

    return fl_read(slot_base(g_active) + OTA_SLOT_HDR + off, buf, len);
}
