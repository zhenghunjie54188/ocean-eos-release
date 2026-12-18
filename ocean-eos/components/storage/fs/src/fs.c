/*
 * fs.c —— 轻量文件系统（POSIX 风格子集 + A/B 双页）
 *
 * 页布局（每页 4 KB，与 kv 同构，便于复用同一套排查经验）：
 *   [0..19]   头部：magic(4) | seq(4) | count(4) | dlen(4) | crc(4)，均小端
 *   [20..]    条目区：{nlen(1) | size(2) | name[nlen] | data[size]} 连续排列
 *
 * crc 只覆盖条目区的 dlen 字节。头部是"提交票据"：
 * 条目写完且 CRC 对得上，这一页才算有效。
 *
 * 分区（必须与 kv 错开，否则两个组件会互相覆盖）：
 *   page0/1  → kv
 *   page2/3  → fs（FS_PAGE_BASE = 8192）
 *
 * 掉电安全的边界（写清楚，避免被过度信任）：
 *   成立：commit 期间任何时刻掉电，至少有一页完整可读。
 *   不成立：fs_write 之后没 commit 就掉电，最近一次写会丢。
 *          —— 这就是 POSIX 的 write/fsync 语义，不是缺陷；
 *          需要"写完即持久"的场景请在写完后立刻 fs_commit。
 */

#include <stddef.h>
#include <string.h>

#include "fs.h"

#include "hdf_types.h"
#include "hdf_system_if.h"
#include "flash_if.h"     /* flash_ops_t / HDF_IFACE_FLASH */
#include "version.h"      /* HDF_ABI_FLASH 等 ABI 数值 */
   /* 装配期契约：按角色取 flash 设备 */
#include "samgr.h"

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
static const fs_svc_t g_fs_svc = {
    .init       = fs_init,
    .format     = fs_format,
    .commit     = fs_commit,
    .file_count = fs_file_count,
    .reset      = fs_reset,
};

static uint8_t g_fs_svc_inited;

int fs_init(void);

static int fs_svc_on_start(void *ctx)
{
    (void)ctx;
    if (g_fs_svc_inited) return FND_OK;
    int rc = fs_init();
    if (rc != FS_OK && rc != FS_E_CRC) return FND_E_STATE;
    g_fs_svc_inited = 1u;
    return FND_OK;
}

static const samgr_ops_t g_fs_svc_ops = { fs_svc_on_start, NULL, NULL };

static const samgr_sa_desc_t g_fs_svc_desc = {
    .id         = SA_ID_FS,
    .deps       = (const samgr_id_t[]){ SA_ID_DEVMGR, 0 },  /* 取 flash 设备：等 devmgr 枚举完 */
    .name       = "fs",
    .iface_type = FS_SVC_IFACE,
    .stage      = (uint8_t)SAMGR_STAGE_DEVICE,
    .flags      = (uint8_t)SA_F_AUTO,   /* V0.9 D-7：迁 AUTO 编排 */
    .ops        = &g_fs_svc_ops,
    .iface      = &g_fs_svc,
};

int fs_register(void)
{
    int rc = samgr_register(&g_fs_svc_desc);
    return (rc == FND_OK || rc == FND_E_STATE) ? FND_OK : rc;
}

#define FS_PAGE_SIZE     4096u
#define FS_HDR_SIZE      20u
#define FS_MAX_IMAGE     (FS_PAGE_SIZE - FS_HDR_SIZE)
#define FS_PAGE_BASE     8192u                 /* page2/3，前方留给 kv */
#define FS_MAGIC         0x31534645u           /* 'E','F','S','1' 反序 */
#define FS_ENTRY_HDR     3u                    /* nlen(1) + size(2) */

typedef struct {
    char     name[FS_NAME_MAX];
    uint8_t  nlen;
    uint16_t off;         /* 条目在 g_image 中的起始偏移 */
    uint16_t size;
} fs_node_t;

static uint8_t   g_image[FS_MAX_IMAGE];
static size_t    g_dlen;
static uint32_t  g_count;
static uint32_t  g_seq;
static uint32_t  g_active;
static int       g_mounted;

static fs_node_t g_nodes[FS_MAX_FILES];

/* 搬移条目用的暂存区（扩展写时需要把节点挪到末尾）。
   放静态区而不是栈上：1 KB 栈在 4 KB 栈的任务里直接爆。 */
static uint8_t g_scratch[FS_MAX_FILE_SIZE + FS_ENTRY_HDR + FS_NAME_MAX];

typedef struct {
    uint8_t  used;
    uint8_t  write;
    char     name[FS_NAME_MAX];
    uint32_t pos;
} fs_fd_t;

static fs_fd_t g_fds[FS_MAX_FDS];

static hdf_device_t       g_dev;
static const flash_ops_t *g_flash;

/* ─────────────────────────── 基础工具 ─────────────────────────── */

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void wr_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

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

static int seq_newer(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

static int name_ok(const char *name)
{
    if (name == NULL || name[0] == '\0') return 0;
    size_t n = strlen(name);
    return (n > 0u && n < FS_NAME_MAX) ? 1 : 0;   /* 必须留结尾 0 */
}

/* ─────────────────────────── 条目索引 ─────────────────────────── */

/* 从 g_image 重建索引；镜像损坏返回 -1（调用方按空 FS 处理） */
static int parse_nodes(void)
{
    size_t off = 0;
    uint32_t n = 0;

    while (off < g_dlen) {
        if (n >= FS_MAX_FILES) return -1;
        if (off + FS_ENTRY_HDR > g_dlen) return -1;

        uint8_t  nlen = g_image[off];
        uint16_t size = rd_u16(&g_image[off + 1]);
        if (nlen == 0u || nlen >= FS_NAME_MAX) return -1;
        if (size > FS_MAX_FILE_SIZE) return -1;

        size_t need = (size_t)FS_ENTRY_HDR + nlen + size;
        if (off + need > g_dlen) return -1;

        g_nodes[n].nlen = nlen;
        memcpy(g_nodes[n].name, &g_image[off + FS_ENTRY_HDR], nlen);
        g_nodes[n].name[nlen] = '\0';
        g_nodes[n].off  = (uint16_t)off;
        g_nodes[n].size = size;

        off += need;
        n++;
    }

    g_count = n;
    return 0;
}

static void sync_hdr_size(uint32_t idx)
{
    wr_u16(&g_image[g_nodes[idx].off + 1], g_nodes[idx].size);
}

static uint8_t *data_ptr(uint32_t idx)
{
    return &g_image[g_nodes[idx].off + FS_ENTRY_HDR + g_nodes[idx].nlen];
}

static int find_node(const char *name)
{
    for (uint32_t i = 0; i < g_count; i++)
        if (strcmp(g_nodes[i].name, name) == 0) return (int)i;
    return -1;
}

static uint32_t entry_len(uint32_t idx)
{
    return (uint32_t)FS_ENTRY_HDR + g_nodes[idx].nlen + g_nodes[idx].size;
}

/* 把节点挪到末尾：扩展写需要连续空间，中间节点无法原地长 */
static int node_to_tail(uint32_t idx)
{
    if (idx + 1u == g_count) return FS_OK;          /* 已在末尾 */

    uint32_t len = entry_len(idx);
    if (g_dlen + len > FS_MAX_IMAGE) return FS_E_NOSPACE;

    memcpy(g_scratch, &g_image[g_nodes[idx].off], len);
    memmove(&g_image[g_nodes[idx].off], &g_image[g_nodes[idx].off + len],
            g_dlen - (g_nodes[idx].off + len));
    g_dlen -= len;
    memcpy(&g_image[g_dlen], g_scratch, len);
    g_dlen += len;

    return (parse_nodes() == 0) ? FS_OK : FS_E_IO;
}

/* 扩展末尾节点到 new_size（空洞填 0） */
static int grow_tail(uint32_t idx, uint32_t new_size)
{
    uint32_t data_off = (uint32_t)(data_ptr(idx) - g_image);
    if (data_off + new_size > FS_MAX_IMAGE) return FS_E_NOSPACE;
    if (new_size > FS_MAX_FILE_SIZE) return FS_E_NOSPACE;

    if (new_size > g_nodes[idx].size) {
        memset(&g_image[data_off + g_nodes[idx].size], 0,
               new_size - g_nodes[idx].size);
        g_nodes[idx].size = (uint16_t)new_size;
        sync_hdr_size(idx);
        g_dlen = data_off + new_size;
    }
    return FS_OK;
}

/* ─────────────────────────── 后端 ─────────────────────────── */

static int bind_flash(void)
{
    if (g_flash != NULL) return FS_OK;

    g_dev = hdf_device_get_role("storage.main");
    if (g_dev == NULL) return FS_E_NODEV;

    g_flash = HDF_SERVICE_GET(g_dev, HDF_IFACE_FLASH, 1, 1, flash_ops_t);
    if (g_flash == NULL || g_flash->read == NULL || g_flash->write == NULL ||
        g_flash->erase == NULL)
        return FS_E_NODEV;
    return FS_OK;
}

static uint32_t page_base(uint32_t page)
{
    return FS_PAGE_BASE + page * FS_PAGE_SIZE;
}

static int erase_page(uint32_t base)
{
    uint32_t esz = (g_flash->erase_size != NULL) ? g_flash->erase_size(g_dev) : FS_PAGE_SIZE;
    if (esz == 0u) esz = FS_PAGE_SIZE;

    for (uint32_t off = 0; off < FS_PAGE_SIZE; off += esz) {
        if (g_flash->erase(g_dev, base + off, esz) != HDF_OK) return FS_E_IO;
    }
    return FS_OK;
}

/* 只读头部并做基本校验：不碰 g_image，便于先比较两页再决定读哪页 */
static int read_hdr(uint32_t page, uint32_t *seq_out, uint32_t *dlen_out,
                    uint32_t *crc_out)
{
    uint8_t hdr[FS_HDR_SIZE];
    uint32_t base = page_base(page);

    if (g_flash->read(g_dev, base, hdr, sizeof(hdr)) != HDF_OK) return 0;
    if (rd_u32(hdr) != FS_MAGIC) return 0;

    uint32_t seq  = rd_u32(&hdr[4]);
    uint32_t dlen = rd_u32(&hdr[12]);
    if (dlen > FS_MAX_IMAGE) return 0;

    *seq_out  = seq;
    *dlen_out = dlen;
    *crc_out  = rd_u32(&hdr[16]);
    return 1;
}

/* 把指定页的条目区载入 g_image 并校验 CRC + 结构；1 成功 / 0 失败 */
static int load_body(uint32_t page, uint32_t dlen, uint32_t crc)
{
    uint32_t base = page_base(page);

    if (g_flash->read(g_dev, base + FS_HDR_SIZE, g_image, dlen) != HDF_OK) return 0;
    if (crc32_of(g_image, dlen) != crc) return 0;

    g_dlen = dlen;                    /* 必须先设，parse_nodes 依赖它 */
    if (parse_nodes() != 0) return 0;

    return 1;
}

/* ─────────────────────────── 挂载 / 提交 ─────────────────────────── */

void fs_reset(void)
{
    memset(g_image, 0, sizeof(g_image));
    memset(g_nodes, 0, sizeof(g_nodes));
    memset(g_fds, 0, sizeof(g_fds));
    g_dlen    = 0;
    g_count   = 0;
    g_seq     = 0;
    g_active  = 0;
    g_mounted = 0;
    g_dev     = NULL;
    g_flash   = NULL;
}

int fs_init(void)
{
    int rc = bind_flash();
    if (rc != FS_OK) return rc;
    /* V0.9 D-7：编排路径由 run_stage→on_start 负责；直接调 init 保持“init 后即 READY”
       （register_ready，不遍历 deps；单测/组件直调未走完整启动序列时与 V0.8 一致） */
    g_fs_svc_inited = 1u;
    (void)samgr_register_ready(&g_fs_svc_desc);

    g_dlen  = 0;
    g_count = 0;
    memset(g_nodes, 0, sizeof(g_nodes));
    memset(g_fds, 0, sizeof(g_fds));

    uint32_t s0 = 0, d0 = 0, c0 = 0, s1 = 0, d1 = 0, c1 = 0;
    int ok0 = read_hdr(0u, &s0, &d0, &c0);
    int ok1 = read_hdr(1u, &s1, &d1, &c1);

    if (!ok0 && !ok1) {
        memset(g_image, 0, sizeof(g_image));
        g_dlen    = 0;
        g_count   = 0;
        g_seq     = 0;
        g_active  = 0;
        g_mounted = 1;
        return FS_E_CRC;              /* 组件可用，但需 format/commit 落盘 */
    }

    /* 优先 seq 更新的那页；该页损坏时回退另一页（回退比"直接判死"更符合现场期望） */
    uint32_t order[2];
    if (ok0 && ok1) {
        order[0] = seq_newer(s1, s0) ? 1u : 0u;
        order[1] = 1u - order[0];
    } else {
        order[0] = ok0 ? 0u : 1u;
        order[1] = 1u - order[0];
    }

    for (int i = 0; i < 2; i++) {
        uint32_t p = order[i];
        uint32_t dl = (p == 0u) ? d0 : d1;
        uint32_t cc = (p == 0u) ? c0 : c1;
        int ok = (p == 0u) ? ok0 : ok1;
        if (!ok) continue;

        if (load_body(p, dl, cc)) {
            g_active  = p;
            g_seq     = (p == 0u) ? s0 : s1;
            g_mounted = 1;
            return FS_OK;
        }
    }

    memset(g_image, 0, sizeof(g_image));
    g_dlen    = 0;
    g_count   = 0;
    g_seq     = 0;
    g_active  = 0;
    g_mounted = 1;
    return FS_E_CRC;
}

int fs_commit(void)
{
    if (!g_mounted) return FS_E_ARG;

    uint32_t target = 1u - g_active;
    uint32_t base   = page_base(target);
    uint8_t  hdr[FS_HDR_SIZE];

    int rc = erase_page(base);
    if (rc != FS_OK) return rc;

    if (g_dlen > 0 &&
        g_flash->write(g_dev, base + FS_HDR_SIZE, g_image, g_dlen) != HDF_OK)
        return FS_E_IO;

    wr_u32(&hdr[0], FS_MAGIC);
    wr_u32(&hdr[4], g_seq + 1u);
    wr_u32(&hdr[8], g_count);
    wr_u32(&hdr[12], (uint32_t)g_dlen);
    wr_u32(&hdr[16], crc32_of(g_image, g_dlen));

    if (g_flash->write(g_dev, base, hdr, sizeof(hdr)) != HDF_OK) return FS_E_IO;

    /* 回读校验：写成功不等于写对了（NOR 位翻转/擦除不彻底都会静默出错） */
    uint8_t chk[FS_HDR_SIZE];
    if (g_flash->read(g_dev, base, chk, sizeof(chk)) != HDF_OK) return FS_E_IO;
    if (memcmp(chk, hdr, sizeof(hdr)) != 0) return FS_E_IO;

    g_active = target;
    g_seq++;
    return FS_OK;
}

int fs_format(void)
{
    if (!g_mounted) {
        int rc = bind_flash();
        if (rc != FS_OK) return rc;
        g_mounted = 1;
    }

    if (erase_page(page_base(0)) != FS_OK) return FS_E_IO;
    if (erase_page(page_base(1)) != FS_OK) return FS_E_IO;

    memset(g_image, 0, sizeof(g_image));
    memset(g_nodes, 0, sizeof(g_nodes));
    memset(g_fds, 0, sizeof(g_fds));
    g_dlen  = 0;
    g_count = 0;
    g_seq   = 0;
    g_active = 1;        /* 下一次 commit 写页 0 */

    return fs_commit();
}

/* ─────────────────────────── 文件操作 ─────────────────────────── */

int fs_open(const char *name, uint32_t flags)
{
    if (!g_mounted) return FS_E_ARG;
    if (!name_ok(name)) return FS_E_ARG;
    if ((flags & (FS_O_READ | FS_O_WRITE)) == 0u) return FS_E_ARG;

    int idx = find_node(name);

    if (idx >= 0 && (flags & FS_O_CREATE) && (flags & FS_O_EXCL))
        return FS_E_EXIST;

    if (idx < 0) {
        if (!(flags & FS_O_CREATE)) return FS_E_NOENT;
        if (g_count >= FS_MAX_FILES) return FS_E_NOSPACE;

        size_t nlen = strlen(name);
        size_t need = FS_ENTRY_HDR + nlen;
        if (g_dlen + need > FS_MAX_IMAGE) return FS_E_NOSPACE;

        g_image[g_dlen] = (uint8_t)nlen;
        wr_u16(&g_image[g_dlen + 1], 0u);
        memcpy(&g_image[g_dlen + FS_ENTRY_HDR], name, nlen);

        g_dlen += need;
        if (parse_nodes() != 0) return FS_E_IO;
        idx = find_node(name);
        if (idx < 0) return FS_E_IO;
    } else if (flags & FS_O_TRUNC) {
        uint32_t data_off = (uint32_t)(data_ptr((uint32_t)idx) - g_image);
        uint32_t tail     = data_off + g_nodes[idx].size;
        memmove(&g_image[data_off], &g_image[tail], g_dlen - tail);
        g_dlen -= g_nodes[idx].size;
        g_nodes[idx].size = 0;
        sync_hdr_size((uint32_t)idx);
        if (parse_nodes() != 0) return FS_E_IO;
        idx = find_node(name);
        if (idx < 0) return FS_E_IO;
    }

    for (uint32_t i = 0; i < FS_MAX_FDS; i++) {
        if (g_fds[i].used) continue;
        g_fds[i].used  = 1;
        g_fds[i].write = (flags & FS_O_WRITE) ? 1u : 0u;
        g_fds[i].pos   = 0;
        memset(g_fds[i].name, 0, sizeof(g_fds[i].name));
        strncpy(g_fds[i].name, name, FS_NAME_MAX - 1u);
        return (int)i;
    }
    return FS_E_NOSPACE;
}

static fs_fd_t *fd_get(int fd)
{
    if (fd < 0 || fd >= (int)FS_MAX_FDS) return NULL;
    return g_fds[fd].used ? &g_fds[fd] : NULL;
}

int fs_read(int fd, void *buf, size_t len, size_t *got)
{
    fs_fd_t *f = fd_get(fd);
    if (f == NULL || got == NULL) return FS_E_BADF;
    if (buf == NULL && len > 0) return FS_E_ARG;

    *got = 0;

    int idx = find_node(f->name);
    if (idx < 0) return FS_E_NOENT;

    uint32_t size = g_nodes[idx].size;
    if (f->pos >= size || len == 0) return FS_OK;

    size_t n = size - f->pos;
    if (n > len) n = len;
    memcpy(buf, data_ptr((uint32_t)idx) + f->pos, n);
    f->pos += (uint32_t)n;
    *got = n;
    return FS_OK;
}

int fs_write(int fd, const void *buf, size_t len)
{
    fs_fd_t *f = fd_get(fd);
    if (f == NULL) return FS_E_BADF;
    if (!f->write) return FS_E_BADF;
    if (buf == NULL && len > 0) return FS_E_ARG;
    if (len == 0) return FS_OK;

    int idx = find_node(f->name);
    if (idx < 0) return FS_E_NOENT;

    uint32_t need = f->pos + (uint32_t)len;
    if (need > FS_MAX_FILE_SIZE) return FS_E_NOSPACE;

    if (need > g_nodes[idx].size) {
        /* 中间节点无法原地扩展：先挪到末尾，再长 */
        if ((uint32_t)idx + 1u != g_count) {
            int rc = node_to_tail((uint32_t)idx);
            if (rc != FS_OK) return rc;
            idx = find_node(f->name);
            if (idx < 0) return FS_E_IO;
        }
        int rc = grow_tail((uint32_t)idx, need);
        if (rc != FS_OK) return rc;
    }

    memcpy(data_ptr((uint32_t)idx) + f->pos, buf, len);
    f->pos += (uint32_t)len;
    return FS_OK;
}

int fs_seek(int fd, uint32_t off)
{
    fs_fd_t *f = fd_get(fd);
    if (f == NULL) return FS_E_BADF;

    int idx = find_node(f->name);
    if (idx < 0) return FS_E_NOENT;
    if (off > g_nodes[idx].size) return FS_E_ARG;   /* 不允许越过末尾 */

    f->pos = off;
    return FS_OK;
}

int fs_tell(int fd, uint32_t *off)
{
    fs_fd_t *f = fd_get(fd);
    if (f == NULL || off == NULL) return FS_E_BADF;
    *off = f->pos;
    return FS_OK;
}

int fs_close(int fd)
{
    fs_fd_t *f = fd_get(fd);
    if (f == NULL) return FS_E_BADF;
    memset(f, 0, sizeof(*f));
    return FS_OK;
}

int fs_unlink(const char *name)
{
    if (!name_ok(name)) return FS_E_ARG;

    int idx = find_node(name);
    if (idx < 0) return FS_E_NOENT;

    uint32_t off = g_nodes[idx].off;
    uint32_t len = entry_len((uint32_t)idx);
    memmove(&g_image[off], &g_image[off + len], g_dlen - (off + len));
    g_dlen -= len;
    if (parse_nodes() != 0) return FS_E_IO;

    /* 关掉仍指向该文件的句柄，避免"删了还能读" */
    for (uint32_t i = 0; i < FS_MAX_FDS; i++)
        if (g_fds[i].used && strcmp(g_fds[i].name, name) == 0) memset(&g_fds[i], 0, sizeof(g_fds[i]));

    return FS_OK;
}

int fs_readdir(uint32_t idx, char *out_name, size_t cap, uint32_t *out_size)
{
    if (idx >= g_count) return FS_E_NOENT;
    if (out_name != NULL && cap == 0) return FS_E_ARG;

    if (out_name != NULL) {
        size_t n = strlen(g_nodes[idx].name);
        if (n + 1u > cap) return FS_E_ARG;
        memcpy(out_name, g_nodes[idx].name, n + 1u);
    }
    if (out_size != NULL) *out_size = g_nodes[idx].size;
    return FS_OK;
}

/* ─────────────────────────── 统计 ─────────────────────────── */

uint32_t fs_active_page(void)  { return g_active; }
uint32_t fs_generation(void)   { return g_seq; }
uint32_t fs_used_bytes(void)   { return (uint32_t)g_dlen; }
uint32_t fs_file_count(void)   { return g_count; }
uint32_t fs_free_bytes(void)
{
    return (g_dlen < FS_MAX_IMAGE) ? (uint32_t)(FS_MAX_IMAGE - g_dlen) : 0u;
}
