/*
 * kv.c —— 键值存储（双页 A/B + CRC）
 *
 * 页布局（每页 4 KB）：
 *   [0..19]  头部：magic(4) | seq(4) | count(4) | dlen(4) | crc(4)   均小端
 *   [20..]   条目区：{klen(1) | vlen(1) | key | val} 连续排列，共 dlen 字节
 *
 * crc 只覆盖条目区的 dlen 字节，不覆盖头部。
 * 于是头部是一张"提交票据"：条目写完且 crc 对得上，这一页才算有效。
 *
 * 断电安全（本组件唯一值得单独说的设计）：
 *   写顺序 = 擦除目标页 → 写条目 → 写头部 → 回读校验 → 切换。
 *   任一步掉电，目标页 magic 仍是 0xFF（无效），原页继续生效。
 *   不会出现"两页都坏"的中间态。
 */

#include <stddef.h>
#include <string.h>

#include "kv.h"

#include "hdf_types.h"
#include "hdf_system_if.h"
#include "flash_if.h"     /* flash_ops_t / HDF_IFACE_FLASH */
#include "version.h"      /* HDF_ABI_FLASH 等 ABI 数值 */
   /* 装配期契约：按角色取 flash 设备 */
#include "samgr.h"

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
static const kv_svc_t g_kv_svc = {
    .init    = kv_init,
    .set_u32 = kv_set_u32,
    .get_u32 = kv_get_u32,
    .commit  = kv_commit,
    .count   = kv_count,
    .reset   = kv_reset,
};

static uint8_t g_kv_svc_inited;

int kv_init(void);

static int kv_svc_on_start(void *ctx)
{
    (void)ctx;
    if (g_kv_svc_inited) return FND_OK;
    int rc = kv_init();
    /* KV_E_CRC = 全新设备/两页皆坏：按空配置可用（组件内已挂载），不算启动失败 */
    if (rc != KV_OK && rc != KV_E_CRC) return FND_E_STATE;
    g_kv_svc_inited = 1u;
    return FND_OK;
}

static const samgr_ops_t g_kv_svc_ops = { kv_svc_on_start, NULL, NULL };

static const samgr_sa_desc_t g_kv_svc_desc = {
    .id         = SA_ID_KV,
    .deps       = (const samgr_id_t[]){ SA_ID_DEVMGR, 0 },  /* 同 fs：flash 设备来自 devmgr */
    .name       = "kv",
    .iface_type = KV_SVC_IFACE,
    .stage      = (uint8_t)SAMGR_STAGE_DEVICE,
    .flags      = (uint8_t)SA_F_AUTO,   /* V0.9 D-7：迁 AUTO 编排（deps devmgr） */
    .ops        = &g_kv_svc_ops,
    .iface      = &g_kv_svc,
};

int kv_register(void)
{
    int rc = samgr_register(&g_kv_svc_desc);
    return (rc == FND_OK || rc == FND_E_STATE) ? FND_OK : rc;
}

#define KV_PAGE_SIZE  4096u
#define KV_HDR_SIZE   20u
#define KV_MAX_IMAGE  (KV_PAGE_SIZE - KV_HDR_SIZE)
#define KV_MAGIC      0x31564B4Du      /* 'M','K','V','1' 反序，只要不等于全 1 即可 */

typedef struct {
    char    key[KV_KEY_MAX];
    uint8_t vlen;
    uint8_t val[KV_VAL_MAX];
} kv_entry_t;

static kv_entry_t g_entries[KV_MAX_ENTRIES];
static uint32_t   g_count;
static uint32_t   g_seq;
static uint32_t   g_active;
static int        g_mounted;

/* 序列化镜像：整页条目区一次性构造，避免"边写边算"产生的半截状态 */
static uint8_t g_image[KV_MAX_IMAGE];

static hdf_device_t       g_dev;
static const flash_ops_t *g_flash;

/* ─────────────────────────── 基础工具 ─────────────────────────── */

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

static uint32_t crc32_of(const uint8_t *p, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    return crc ^ 0xFFFFFFFFu;
}

/* a 是否比 b 新（考虑 32 位回绕） */
static int seq_newer(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

static int key_ok(const char *key)
{
    if (key == NULL || key[0] == '\0') return 0;
    return strlen(key) < KV_KEY_MAX;
}

static kv_entry_t *find(const char *key)
{
    for (uint32_t i = 0; i < g_count; i++)
        if (strncmp(g_entries[i].key, key, KV_KEY_MAX) == 0) return &g_entries[i];
    return NULL;
}

/* ─────────────────────────── 序列化 ─────────────────────────── */

static int serialize(void)
{
    size_t off = 0;

    for (uint32_t i = 0; i < g_count; i++) {
        size_t klen = strlen(g_entries[i].key);
        size_t need = 2u + klen + g_entries[i].vlen;
        if (off + need > sizeof(g_image)) return -1;

        g_image[off++] = (uint8_t)klen;
        g_image[off++] = g_entries[i].vlen;
        memcpy(&g_image[off], g_entries[i].key, klen);
        off += klen;
        memcpy(&g_image[off], g_entries[i].val, g_entries[i].vlen);
        off += g_entries[i].vlen;
    }
    return (int)off;
}

static int deserialize(size_t len)
{
    size_t off = 0;
    g_count = 0;

    while (off < len) {
        if (off + 2u > len) return -1;

        size_t klen = g_image[off];
        size_t vlen = g_image[off + 1u];
        off += 2u;

        if (klen == 0 || klen >= KV_KEY_MAX || vlen > KV_VAL_MAX) return -1;
        if (off + klen + vlen > len) return -1;
        if (g_count >= KV_MAX_ENTRIES) return -1;

        kv_entry_t *e = &g_entries[g_count++];
        memset(e, 0, sizeof(*e));
        memcpy(e->key, &g_image[off], klen);
        off += klen;
        memcpy(e->val, &g_image[off], vlen);
        e->vlen = (uint8_t)vlen;
        off += vlen;
    }
    return 0;
}

/* ─────────────────────────── 页操作 ─────────────────────────── */

/* 只读头部，判断这一页是否有效；有效则返回 seq 与 dlen */
static int probe_page(uint32_t page, uint32_t *out_seq, uint32_t *out_dlen)
{
    uint8_t  hdr[KV_HDR_SIZE];
    uint32_t base = page * KV_PAGE_SIZE;

    if (g_flash->read(g_dev, base, hdr, sizeof(hdr)) != HDF_OK) return KV_E_IO;
    if (rd_u32(&hdr[0]) != KV_MAGIC) return KV_E_CRC;

    uint32_t dlen = rd_u32(&hdr[12]);
    if (dlen > KV_MAX_IMAGE) return KV_E_CRC;

    *out_seq  = rd_u32(&hdr[4]);
    *out_dlen = dlen;
    return KV_OK;
}

/* 完整读取并校验一页，成功后 g_entries/g_count 就是它 */
static int load_page(uint32_t page, uint32_t *out_seq)
{
    uint8_t  hdr[KV_HDR_SIZE];
    uint32_t base = page * KV_PAGE_SIZE;

    if (g_flash->read(g_dev, base, hdr, sizeof(hdr)) != HDF_OK) return KV_E_IO;
    if (rd_u32(&hdr[0]) != KV_MAGIC) return KV_E_CRC;

    uint32_t seq   = rd_u32(&hdr[4]);
    uint32_t count = rd_u32(&hdr[8]);
    uint32_t dlen  = rd_u32(&hdr[12]);
    uint32_t want  = rd_u32(&hdr[16]);

    if (dlen > KV_MAX_IMAGE || count > KV_MAX_ENTRIES) return KV_E_CRC;

    if (dlen > 0 && g_flash->read(g_dev, base + KV_HDR_SIZE, g_image, dlen) != HDF_OK)
        return KV_E_IO;

    if (crc32_of(g_image, dlen) != want) return KV_E_CRC;
    if (deserialize(dlen) != 0) return KV_E_CRC;
    if (g_count != count) return KV_E_CRC;

    *out_seq = seq;
    return KV_OK;
}

/* ─────────────────────────── 对外接口 ─────────────────────────── */

int kv_init(void)
{
    g_mounted = 0;
    g_count = 0;
    g_seq = 0;
    g_active = 0;

    g_dev = hdf_device_get_role("storage.main");
    if (g_dev == NULL) return KV_E_NODEV;

    g_flash = HDF_SERVICE_GET(g_dev, HDF_IFACE_FLASH, HDF_ABI_FLASH, HDF_ABI_FLASH,
                              flash_ops_t);
    if (g_flash == NULL) {
        (void)hdf_device_put(g_dev);
        g_dev = NULL;
        return KV_E_NODEV;
    }

    uint32_t seq0 = 0, dlen0 = 0, seq1 = 0, dlen1 = 0;
    int ok0 = (probe_page(0, &seq0, &dlen0) == KV_OK);
    int ok1 = (probe_page(1, &seq1, &dlen1) == KV_OK);

    g_mounted = 1;
    /* V0.9 D-7：编排路径由 run_stage→on_start 负责；直接调 init 保持“init 后即 READY”
       （register_ready，不遍历 deps；单测/组件直调未走完整启动序列时与 V0.8 一致） */
    g_kv_svc_inited = 1u;
    (void)samgr_register_ready(&g_kv_svc_desc);

    if (!ok0 && !ok1) {
        /* 全新设备或两页都被破坏：按空配置启动，调用方写默认值后 commit 即可 */
        g_seq = 0;
        g_active = 0;
        return KV_E_CRC;
    }

    uint32_t pick = (ok0 && ok1) ? (seq_newer(seq1, seq0) ? 1u : 0u) : (ok0 ? 0u : 1u);

    uint32_t seq = 0;
    if (load_page(pick, &seq) != KV_OK) {
        /* 头部有效但内容校验失败：退回另一页 */
        uint32_t other = pick ^ 1u;
        if (load_page(other, &seq) != KV_OK) return KV_E_CRC;
        pick = other;
    }

    g_active = pick;
    g_seq = seq;
    return KV_OK;
}

uint32_t kv_active_page(void) { return g_active; }
uint32_t kv_generation(void)  { return g_seq; }
uint32_t kv_count(void)       { return g_count; }

int kv_set_u32(const char *key, uint32_t v)
{
    if (!key_ok(key)) return KV_E_ARG;
    if (!g_mounted) return KV_E_NODEV;

    kv_entry_t *e = find(key);
    if (e == NULL) {
        if (g_count >= KV_MAX_ENTRIES) return KV_E_NOSPACE;
        e = &g_entries[g_count++];
        memset(e, 0, sizeof(*e));
        strncpy(e->key, key, KV_KEY_MAX - 1);
    }

    e->vlen = 4;
    wr_u32(e->val, v);
    return KV_OK;
}

int kv_get_u32(const char *key, uint32_t *out)
{
    if (!key_ok(key) || out == NULL) return KV_E_ARG;

    kv_entry_t *e = find(key);
    if (e == NULL) return KV_E_NOENT;
    if (e->vlen != 4) return KV_E_ARG;         /* 类型不符 */

    *out = rd_u32(e->val);
    return KV_OK;
}

int kv_set_str(const char *key, const char *v)
{
    if (!key_ok(key) || v == NULL) return KV_E_ARG;
    if (!g_mounted) return KV_E_NODEV;

    size_t vlen = strlen(v);
    if (vlen > KV_VAL_MAX) return KV_E_NOSPACE;

    kv_entry_t *e = find(key);
    if (e == NULL) {
        if (g_count >= KV_MAX_ENTRIES) return KV_E_NOSPACE;
        e = &g_entries[g_count++];
        memset(e, 0, sizeof(*e));
        strncpy(e->key, key, KV_KEY_MAX - 1);
    }

    e->vlen = (uint8_t)vlen;
    memcpy(e->val, v, vlen);
    return KV_OK;
}

int kv_get_str(const char *key, char *buf, size_t len)
{
    if (!key_ok(key) || buf == NULL || len == 0) return KV_E_ARG;

    kv_entry_t *e = find(key);
    if (e == NULL) return KV_E_NOENT;

    size_t n = (e->vlen < len - 1u) ? e->vlen : len - 1u;
    memcpy(buf, e->val, n);
    buf[n] = '\0';
    return KV_OK;
}

int kv_del(const char *key)
{
    if (!key_ok(key)) return KV_E_ARG;

    for (uint32_t i = 0; i < g_count; i++) {
        if (strncmp(g_entries[i].key, key, KV_KEY_MAX) == 0) {
            memmove(&g_entries[i], &g_entries[i + 1u],
                    (g_count - i - 1u) * sizeof(kv_entry_t));
            g_count--;
            return KV_OK;
        }
    }
    return KV_E_NOENT;
}

int kv_commit(void)
{
    if (!g_mounted || g_flash == NULL) return KV_E_NODEV;

    int dlen = serialize();
    if (dlen < 0) return KV_E_NOSPACE;

    uint32_t target = g_active ^ 1u;
    uint32_t base   = target * KV_PAGE_SIZE;
    uint32_t seq    = g_seq + 1u;
    uint32_t crc    = crc32_of(g_image, (size_t)dlen);

    /* 1. 擦除目标页 */
    uint32_t esz = (g_flash->erase_size != NULL) ? g_flash->erase_size(g_dev) : KV_PAGE_SIZE;
    if (esz == 0) esz = KV_PAGE_SIZE;
    for (uint32_t off = 0; off < KV_PAGE_SIZE; off += esz) {
        if (g_flash->erase(g_dev, base + off, esz) != HDF_OK) return KV_E_IO;
    }

    /* 2. 写条目（此时目标页仍无有效头部） */
    if (dlen > 0 && g_flash->write(g_dev, base + KV_HDR_SIZE, g_image, (size_t)dlen) != HDF_OK)
        return KV_E_IO;

    /* 3. 写头部：提交 */
    uint8_t hdr[KV_HDR_SIZE];
    wr_u32(&hdr[0],  KV_MAGIC);
    wr_u32(&hdr[4],  seq);
    wr_u32(&hdr[8],  g_count);
    wr_u32(&hdr[12], (uint32_t)dlen);
    wr_u32(&hdr[16], crc);
    if (g_flash->write(g_dev, base, hdr, sizeof(hdr)) != HDF_OK) return KV_E_IO;

    /* 4. 回读校验：写完不验，等于没写 */
    uint32_t vseq = 0;
    if (load_page(target, &vseq) != KV_OK || vseq != seq) return KV_E_IO;

    g_active = target;
    g_seq = seq;
    return KV_OK;
}

int kv_erase_all(void)
{
    if (!g_mounted || g_flash == NULL) return KV_E_NODEV;

    for (uint32_t page = 0; page < 2u; page++) {
        uint32_t base = page * KV_PAGE_SIZE;
        uint32_t esz = (g_flash->erase_size != NULL) ? g_flash->erase_size(g_dev) : KV_PAGE_SIZE;
        if (esz == 0) esz = KV_PAGE_SIZE;
        for (uint32_t off = 0; off < KV_PAGE_SIZE; off += esz) {
            if (g_flash->erase(g_dev, base + off, esz) != HDF_OK) return KV_E_IO;
        }
    }

    g_count = 0;
    g_seq = 0;
    g_active = 0;
    return KV_OK;
}

void kv_reset(void)
{
    if (g_dev != NULL) {
        (void)hdf_device_put(g_dev);
        g_dev = NULL;
    }
    g_flash = NULL;
    g_mounted = 0;
    g_count = 0;
    g_seq = 0;
    g_active = 0;
    memset(g_entries, 0, sizeof(g_entries));
}
