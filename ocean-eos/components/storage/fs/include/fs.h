/**
 * @file fs.h
 * @brief 轻量文件系统（POSIX 风格子集 + A/B 双页）
 * @ingroup group_comp_fs
 */

/*
 * fs.h —— 轻量文件系统（POSIX 风格子集 + A/B 双页）
 *
 * 为什么自己写而不直接引 LittleFS/FatFs（Q-V2-1 裁决：自研轻量）：
 *   1. 本轮只需要"掉电不掉文件"，不需要 FAT 的兼容性、目录树、长文件名
 *   2. 引第三方要接它的配置系统（LittleFS 的 lfs_config 回调、FatFs 的 diskio），
 *      接入成本比实现本身高，且会把 RAM 账推高（R2）
 *   3. ota 组件只需要"整块写 + 整块读 + 校验"，扁平结构足够
 *
 * 与 kv 的关系：**不共用页**。kv 占 page0/1，fs 占 page2/3（见 fs.c 的
 * FS_PAGE_BASE），互不干扰。共用页会让两个组件的 commit 互相覆盖。
 *
 * 掉电安全模型（与 kv 同一套思路，但粒度不同）：
 *   本组件把「整个文件系统镜像」当成一次事务：写另一页 → 回读校验 → 切换。
 *   代价是每次 commit 都要重写全镜像（4 KB），换来的是"任何时刻至少一页完整"。
 *   适合"配置 + 小文件"场景；大文件/频繁追加需要真文件系统，属 V0.3+。
 *
 * 用法：
 *   fs_init()                    挂载
 *   fs_format()                  仅首次/恢复出厂
 *   fd = fs_open("a.txt", FS_O_WRITE | FS_O_CREATE | FS_O_TRUNC)
 *   fs_write(fd, buf, len)
 *   fs_close(fd)
 *   fs_commit()                  ← 这一步之后才真正落盘
 */

#ifndef FS_H
#define FS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FS_OK          0
#define FS_E_ARG     (-1)   /* 参数非法（名字过长、缓冲为空…） */
#define FS_E_NODEV   (-2)   /* 找不到 storage 角色 */
#define FS_E_NOENT   (-3)   /* 文件不存在 */
#define FS_E_NOSPACE (-4)   /* 文件数或总容量超限 */
#define FS_E_IO      (-5)   /* 后端读写/擦除失败 */
#define FS_E_CRC     (-6)   /* 两页都不可用（新设备或已损坏） */
#define FS_E_BADF    (-7)   /* 句柄无效 / 未打开 */
#define FS_E_EXIST   (-8)   /* 已存在（FS_O_EXCL） */

/* 打开标志 */
#define FS_O_READ    0x01u
#define FS_O_WRITE   0x02u
#define FS_O_CREATE  0x04u
#define FS_O_TRUNC   0x08u
#define FS_O_EXCL    0x10u

#ifndef FS_NAME_MAX
#define FS_NAME_MAX       16u     /* 含结尾 0 */
#endif
#ifndef FS_MAX_FILES
#define FS_MAX_FILES      8u
#endif
#ifndef FS_MAX_FILE_SIZE
#define FS_MAX_FILE_SIZE  1024u   /* 单文件上限 */
#endif
#ifndef FS_MAX_FDS
#define FS_MAX_FDS        4u
#endif

/**
 * @brief  挂载：选有效页（seq 更大且 CRC 通过）载入内存镜像
 * @return FS_OK / FS_E_CRC（两页都无效：按空文件系统启动，需 format/commit）
 * @note   返回 FS_E_CRC 时组件仍可用（内存里是空的），只是还没落盘。
 *         这样"新设备首次上电"不必特殊分支。
 */
int fs_init(void);

/** @brief 擦除两页并建空文件系统（内存 + 落盘） */
int fs_format(void);

/**
 * @brief 打开文件
 * @param name   文件名（不含路径；本组件是扁平结构）
 * @param flags  FS_O_* 组合
 * @return fd(>=0) / FS_E_*
 * @note   FS_O_WRITE 但无 FS_O_CREATE 且文件不存在 → FS_E_NOENT
 *         FS_O_TRUNC 只清内容，不释放条目（便于"覆盖写"不做重排）
 */
int fs_open(const char *name, uint32_t flags);

/** @brief 读；*got 返回实际字节数（到文件末尾时可能小于 len，且仍返回 FS_OK） */
int fs_read(int fd, void *buf, size_t len, size_t *got);

/** @brief 从当前位置写；超出当前大小会扩展（中间空洞填 0） */
int fs_write(int fd, const void *buf, size_t len);

/** @brief 定位到绝对偏移（允许 seek 到末尾，越界返回 FS_E_ARG） */
int fs_seek(int fd, uint32_t off);

/** @brief 当前偏移 */
int fs_tell(int fd, uint32_t *off);

/** @brief 关闭句柄；不落盘（落盘由 fs_commit 决定） */
int fs_close(int fd);

/** @brief 删除文件；不落盘 */
int fs_unlink(const char *name);

/**
 * @brief  按序号枚举目录
 * @param  idx       0 开始；超出返回 FS_E_NOENT 表示枚举结束
 * @param  out_name  输出文件名缓冲，可为 NULL（只看数量时）
 * @param  cap       out_name 容量；out_name 非 NULL 时必须 > 0
 * @param  out_size  输出文件大小，可为 NULL
 * @return FS_OK / FS_E_NOENT / FS_E_ARG
 */
int fs_readdir(uint32_t idx, char *out_name, size_t cap, uint32_t *out_size);

/**
 * @brief  把内存镜像提交到"另一页"，成功后切换
 * @return FS_OK / FS_E_IO / FS_E_NOSPACE
 * @note   写顺序：擦目标页 → 写条目区 → 写头部 → 回读校验 → 切换。
 *         任一步失败都保持原页有效（不会出现两页都坏）。
 */
int fs_commit(void);

/** @brief 当前生效页（0/1）与代数（每次 commit +1） */
uint32_t fs_active_page(void);
uint32_t fs_generation(void);

/** @brief 已用字节（条目区）、文件数、空闲字节 */
uint32_t fs_used_bytes(void);
uint32_t fs_file_count(void);
uint32_t fs_free_bytes(void);

/** @brief 仅单测：清内存状态，不碰 Flash */
void fs_reset(void);

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
#define FS_SVC_IFACE "fs"
typedef struct {
    int      (*init)(void);
    int      (*format)(void);
    int      (*commit)(void);
    uint32_t (*file_count)(void);
    void     (*reset)(void);
} fs_svc_t;

#ifdef __cplusplus
}
#endif

#endif /* FS_H */
