/*
 * devmgr.c —— 设备管理器：Host × init_level 两级 probe（V0.4 W3）
 *
 * 为什么要有这一层（立项报告 §4.3）：
 *   改造前 hdf_init() 是一层循环：把所有设备按 init_level 顺序 probe。
 *   这在"设备 = 一堆互不相干的器件"时够用，但回答不了两个问题：
 *     - 这一批设备属于哪个控制器 / 哪个总线域？
 *     - 这批设备要不要对外提供服务（还是只给本域内部用）？
 *   于是引入逻辑 Host：一类控制器一个 host，host 带自己的服务发布策略。
 *
 * 顺序规则（改了要同步改 hdf.h 注释与 02 §2.6）：
 *   1. init_level 在外层，host 在内层 —— 全局档位序
 *   2. 同一 host 同一档位内，按描述表顺序
 *   3. 未走 host 注册的设备（单测 / 兼容路径）在每个档位里排在所有 host 之后
 *
 * 第 1 条是 V0.4.1 改的：原来 host 在外层，跨 host 的依赖（A host 的器件依赖
 * B host 的控制器）只能靠 host 注册顺序保证 —— 生成器排对了才不出事，手写 host 表
 * 就是一颗雷。改成档位在外层后，这类依赖自动成立，"顺序对不对"不再需要人记住。
 * 代价是每档多一层 host 循环（host 数 ≤ 8，可忽略）。
 *
 * 不加的东西（D-V4-2）：进程、IPC、IO Dispatcher 序列化。MCU 上全是同一地址空间
 * 的静态调用，"跨进程"这层只有开销没有收益。
 */

#include <stddef.h>

#include "hdf_internal.h"

/* 在指定 host 的指定档位上 probe；返回该档第一个 required 设备的错误码 */
static int probe_host_level(const hdf_host_t *host, uint8_t level, uint32_t *probed)
{
    int first_required_error = HDF_OK;

    for (uint32_t i = 0; i < hdf_desc_slot_count(); i++) {
        const hdf_host_t        *owner = NULL;
        const hdf_device_desc_t *d     = hdf_desc_slot_get(i, &owner);
        if (d == NULL || owner != host) continue;
        if (d->init_level != level) continue;

        int rc = hdf_device_probe_in_host(d, host);
        if (probed != NULL) (*probed)++;
        if (rc == HDF_OK) continue;

        /* 失败策略（02 §2.6）：默认记录 + 继续；
           required 的设备失败则整机进安全模式 */
        if (d->required) {
            HDF_LOG_E("%s 是 required 设备，probe 失败 → 应进入安全模式", d->path);
            if (first_required_error == HDF_OK) first_required_error = rc;
        }
    }
    return first_required_error;
}

int hdf_devmgr_init(void)
{
    uint32_t probed = 0;

    /* 先让 MCU 层准备好控制器（时钟、LL 绑定）。失败意味着板级配置错了。 */
    int mcu_rc = hdf_mcu_init();
    if (mcu_rc != HDF_OK) {
        HDF_LOG_E("hdf_mcu_init 失败 %d：控制器层不可用", mcu_rc);
        return mcu_rc;
    }

    /* 概要：注册了哪些 host、各带几个设备。放在 probe 之前打，
       这样即使某个 host 的设备全部 probe 失败，也能看到它本来该有几个。
       空 host 不打印 —— 默认 host 常驻存在，每次启动多一行噪音没有信息量。 */
    for (uint32_t h = 0; h < hdf_host_count(); h++) {
        const hdf_host_t *host = hdf_host_at(h);
        if (host == NULL || host->device_count == 0u) continue;
        HDF_LOG_I("%s: %u 个设备（class=%s policy=%s）",
                  host->name, (unsigned)host->device_count,
                  (host->controller_class != NULL) ? host->controller_class : "-",
                  (host->policy == HDF_POLICY_NONE) ? "none" : "public");
    }

    int first_required_error = HDF_OK;

    /* ① 全局档位序：每一档里跑遍所有 host，再跑默认 host */
    for (uint8_t level = 0; level <= HDF_INIT_MAX; level++) {
        for (uint32_t h = 0; h < hdf_host_count(); h++) {
            const hdf_host_t *host = hdf_host_at(h);
            if (host == NULL) continue;
            int rc = probe_host_level(host, level, &probed);
            if (first_required_error == HDF_OK) first_required_error = rc;
        }
        int rc = probe_host_level(hdf_default_host(), level, &probed);
        if (first_required_error == HDF_OK) first_required_error = rc;
    }

    if (hdf_host_count() == 0u) {
        HDF_LOG_I("未注册任何 host：全部 %u 个设备由 host.default 承载", (unsigned)probed);
    }
    return first_required_error;
}

int hdf_init(void)
{
    return hdf_devmgr_init();
}

void hdf_deinit(void)
{
    for (uint32_t i = 0; i < HDF_MAX_DEVICES; i++) {
        struct hdf_device *d = hdf_device_pool_index(i);
        if (d == NULL || !hdf_device_is_used(d)) continue;
        if (d->driver != NULL && d->driver->release != NULL)
            d->driver->release(d);
        d->state = HDF_DEV_UNUSED;
        hdf_device_free(d);
    }
}

/* ─────────────────────────── probe ───────────────────────────
 *
 * V0.5：从 core/registry.c 移到 host/。probe 是"设备怎么被 bring up"，
 * 和 init_level × host 的调度是同一件事的两个粒度；放在注册表文件里
 * 会让"注册"与"启动"共用一份文件，改一处要读全篇。
 */

int hdf_device_probe(const hdf_device_desc_t *desc)
{
    return hdf_device_probe_in_host(desc, hdf_desc_host_of(desc));
}

int hdf_device_probe_in_host(const hdf_device_desc_t *desc, const hdf_host_t *host)
{
    if (desc == NULL || desc->path == NULL || desc->driver == NULL) return HDF_E_INVAL;
    if (host == NULL) host = hdf_default_host();

    const hdf_driver_entry_t *drv = hdf_driver_find(desc->driver);
    if (drv == NULL) {
        HDF_LOG_E("probe %s: driver \"%s\" 未注册", desc->path, desc->driver);
        return HDF_E_NODEV;
    }

    struct hdf_device *dev = hdf_device_alloc(desc);
    if (dev == NULL) {
        HDF_LOG_E("probe %s: 设备池已满（上限 %u）", desc->path, (unsigned)HDF_MAX_DEVICES);
        return HDF_E_NOMEM;
    }
    dev->driver = drv;
    dev->state  = HDF_DEV_BOUND;
    dev->host   = host;
    /* 发布策略在 probe 成功前就定好：驱动 bind/init 里可能已经按 host 判断过
       "要不要对外提供"，晚一步设置会让这两处结论不一致。 */
    dev->published = (host->policy == HDF_POLICY_NONE) ? 0u : 1u;

    /* bind：只解析配置、取依赖，不做 IO（H3） */
    int rc = drv->bind(dev);
    if (rc != HDF_OK) {
        HDF_LOG_E("probe %s: bind 失败 %d", desc->path, rc);
        dev->driver = NULL;
        hdf_device_free(dev);
        return rc;
    }

    /* init：碰硬件；可阻塞 */
    if (drv->init != NULL) {
        rc = drv->init(dev);
        if (rc != HDF_OK) {
            HDF_LOG_E("probe %s: init 失败 %d", desc->path, rc);
            if (drv->release != NULL) drv->release(dev);
            dev->driver = NULL;
            hdf_device_free(dev);
            return rc;
        }
    }

    dev->state = HDF_DEV_READY;
    HDF_LOG_I("probe %s: ok (driver=%s host=%s)", desc->path, desc->driver, host->name);
    return HDF_OK;
}

/* ─────────────────────────── 清表（仅单测）─────────────────────────── */

void hdf_registry_reset(void)
{
    /* 关键：先让所有已绑定设备走 release，再清表。
       驱动私有对象池（gpio pins / leds 等）都是静态的，若不 release 就清表，
       这些槽位永远不归还——单测里重复 prepare 几次就会把池耗尽，
       表现是 bind 返回 HDF_E_NOMEM，极难定位。 */
    hdf_deinit();

    hdf_driver_registry_reset();
    hdf_desc_registry_reset();
    hdf_device_pool_reset();
    hdf_host_registry_reset();
}
