/*
 * test_registry.c —— 注册表三分后的语义用例（device / driver / host）
 *
 * 为什么单独一个用例：
 *   V0.5 把 354 行的 registry.c 拆成 driver_registry.c / device_registry.c /
 *   host_registry.c，并把 probe 移到 host/devmgr.c。拆文件的典型风险不是编译错，
 *   而是**语义悄悄变了**：host 注册失败的回滚漏一半、reset 少清一张表、
 *   probe 拿不到归属 host。这些现象在整机用例里会被掩盖（有默认 host 兜着），
 *   只有直接按表断言才看得见。
 *
 * 只依赖：框架三张表 + manager 查找 + utils/log（无 KAL port、无总线和寄存器）。
 */

#include <stdio.h>
#include <string.h>

#include "driver_framework.h"
#include "hdf_internal.h"

static int g_fail;

#define CHECK(c, m) do {                                                        \
    if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, (m)); g_fail++; } \
} while (0)

/* ─── 测试替身：一个最小驱动 + 一片最小服务接口 ─── */

static int  g_bind_calls, g_init_calls, g_release_calls;
static int  g_bind_rc;

static int fake_ops_ping(hdf_device_t dev) { return (dev != NULL) ? 1 : 0; }

static const struct { int (*ping)(hdf_device_t); } g_fake_ops = { fake_ops_ping };

static int fake_bind(hdf_device_t dev)
{
    g_bind_calls++;
    if (g_bind_rc != HDF_OK) return g_bind_rc;
    dev->service_ops  = &g_fake_ops;
    dev->service_type = HDF_IFACE_GPIO;
    dev->service_abi  = HDF_ABI_GPIO;
    return HDF_OK;
}

static int fake_init(hdf_device_t dev) { (void)dev; g_init_calls++; return HDF_OK; }
static void fake_release(hdf_device_t dev) { (void)dev; g_release_calls++; }

static const hdf_driver_entry_t g_fake_driver = {
    .name = "fake", .bind = fake_bind, .init = fake_init, .release = fake_release,
};

static const hdf_device_desc_t g_dev_a = {
    .path = "/dev/fakeA", .driver = "fake", .role = "fake.a",
    .init_level = HDF_INIT_CONTROLLER, .required = 1,
};

static const hdf_device_desc_t g_dev_b = {
    .path = "/dev/fakeB", .driver = "fake", .role = "fake.b",
    .init_level = HDF_INIT_DEVICE,
};

/* devmgr.c 被链进来就会引用 hdf_mcu_init。正常构建由 controller/<soc>/ 提供；
   无 OS 的逻辑自检只编 framework，因此用 -DEOS_REGISTRY_LOGICTEST 让本文件顶上，
   避免两处定义冲突（同一个符号只能有一个强定义）。 */
#ifdef EOS_REGISTRY_LOGICTEST
int hdf_mcu_init(void) { return HDF_OK; }
#endif

static void reset_all(void)
{
    g_bind_calls = g_init_calls = g_release_calls = 0;
    g_bind_rc = HDF_OK;
    hdf_registry_reset();
}

int main(void)
{
    /* ── 1. 驱动表 ── */
    reset_all();
    CHECK(hdf_driver_count() == 0u, "初始驱动表为空");
    CHECK(hdf_driver_register(&g_fake_driver) == HDF_OK, "注册驱动");
    CHECK(hdf_driver_register(&g_fake_driver) == HDF_E_STATE, "重名必须拒（否则设备静默用错驱动）");
    CHECK(hdf_driver_count() == 1u, "重名失败不占槽位");
    CHECK(hdf_driver_register(NULL) == HDF_E_INVAL, "空入口必须拒");

    /* ── 2. 描述槽 + 默认 host ── */
    CHECK(hdf_device_register(&g_dev_a) == HDF_OK, "登记一个描述");
    CHECK(hdf_device_count() == 1u, "描述槽计数");
    CHECK(hdf_host_count() == 0u, "未注册 host 时 host 表为空");
    CHECK(strcmp(hdf_default_host()->name, "host.default") == 0, "默认 host 名");
    CHECK(hdf_default_host()->policy == HDF_POLICY_PUBLIC,
          "默认 host 必须 PUBLIC（否则老用例的 find_first 一夜失效）");

    /* 非法描述：缺 driver 名 */
    const hdf_device_desc_t bad = { .path = "/dev/bad", .driver = NULL };
    CHECK(hdf_device_register(&bad) == HDF_E_INVAL, "缺 driver 名必须拒");
    CHECK(hdf_device_count() == 1u, "被拒的描述不占槽位");

    /* ── 3. probe：bind/init 顺序与失败回滚 ── */
    CHECK(hdf_device_probe(&g_dev_a) == HDF_OK, "probe 成功");
    CHECK(g_bind_calls == 1 && g_init_calls == 1, "bind 先于 init 各一次");

    hdf_device_t d = hdf_device_get("/dev/fakeA");
    CHECK(d != NULL, "按路径取设备");
    CHECK(d != NULL && d->state == HDF_DEV_READY, "设备已就绪");
    CHECK(d != NULL && hdf_device_published(d) == 1u, "默认 host 下默认发布");
    CHECK(d != NULL && hdf_device_caps(d) == 0u, "未声明能力位返回 0 而不是报错");
    CHECK(hdf_device_put(d) == HDF_OK, "归还引用");
    CHECK(hdf_device_put(d) == HDF_E_STATE, "多还必须报错（暴露调用方逻辑错）");

    CHECK(hdf_device_get("/dev/nosuch") == NULL, "取不存在的路径返回 NULL");
    CHECK(hdf_device_get_role("fake.a") == hdf_device_get_role("fake.a"),
          "按角色查找稳定");
    CHECK(hdf_device_find_first(HDF_IFACE_GPIO) != NULL, "服务发现可见");

    /* 服务契约校验：类型不符必须拒 */
    CHECK(HDF_SERVICE_GET(d, HDF_IFACE_GPIO, HDF_ABI_GPIO, HDF_ABI_GPIO, void) != NULL,
          "类型与 ABI 匹配时返回接口");
    CHECK(hdf_service_check(d, HDF_IFACE_I2C, 1u, 1u) == NULL, "类型不符必须返回 NULL");

    /* bind 失败：不得留下半成品对象 */
    reset_all();
    (void)hdf_driver_register(&g_fake_driver);
    g_bind_rc = HDF_E_IO;
    CHECK(hdf_device_probe(&g_dev_a) == HDF_E_IO, "bind 失败如实返回");
    CHECK(hdf_device_get("/dev/fakeA") == NULL, "bind 失败不留设备");
    CHECK(g_init_calls == 0, "bind 失败不进入 init");
    CHECK(hdf_device_count() == 0u, "直接 probe 不占描述槽");

    /* ── 4. Host 注册与整体回滚 ── */
    reset_all();
    (void)hdf_driver_register(&g_fake_driver);

    const hdf_device_desc_t host_devs[2] = { g_dev_a, g_dev_b };
    const hdf_host_t host_none = {
        .name = "host.none", .controller_class = HDF_IFACE_GPIO,
        .devices = host_devs, .device_count = 2u, .policy = HDF_POLICY_NONE,
    };
    CHECK(hdf_host_register(&host_none) == HDF_OK, "注册 host（带 2 个设备）");
    CHECK(hdf_host_count() == 1u, "host 表计数");
    CHECK(hdf_device_count() == 2u, "host 的设备一并登记");

    CHECK(hdf_host_register(&host_none) == HDF_E_STATE, "host 重名必须拒");

    /* 回滚：host 里混入一个非法描述，整体必须不生效 */
    const hdf_device_desc_t rollback_devs[2] = { g_dev_a, { .path = "/dev/x", .driver = NULL } };
    const hdf_host_t host_bad = {
        .name = "host.bad", .devices = rollback_devs, .device_count = 2u,
        .policy = HDF_POLICY_PUBLIC,
    };
    uint32_t before_devs = hdf_device_count();
    CHECK(hdf_host_register(&host_bad) == HDF_E_INVAL, "含非法描述的 host 必须整体失败");
    CHECK(hdf_device_count() == before_devs, "失败要回滚已登记的那半个（不然启动后才查不到角色）");
    CHECK(hdf_host_count() == 1u, "失败不占 host 槽位");

    /* policy=NONE：按角色可取，服务发现不可见。
       注意必须用 in_host 变体：hdf_device_probe() 按**描述指针**反查归属 host，
       而 host 表里存的是 host_devs[] 的副本地址，不是 &g_dev_a —— 用错就会
       静默落到 host.default（这正是"单测直接 probe"的兼容路径）。 */
    CHECK(hdf_device_probe_in_host(&host_devs[0], &host_none) == HDF_OK,
          "probe（policy=NONE 的 host 内）");
    d = hdf_device_get_role("fake.a");
    CHECK(d != NULL, "policy=NONE 仍可按角色取");
    CHECK(d != NULL && hdf_device_published(d) == 0u, "policy=NONE 不发布");
    CHECK(d != NULL && strcmp(hdf_device_host_name(d), "host.none") == 0, "归属 host 正确");
    if (d != NULL) (void)hdf_device_put(d);
    CHECK(hdf_device_find_first(HDF_IFACE_GPIO) == NULL, "不发布的设备不出现在服务发现里");

    /* ── 5. 清表 ── */
    uint32_t rel_before = (uint32_t)g_release_calls;
    hdf_registry_reset();
    CHECK(hdf_driver_count() == 0u, "reset 清驱动表");
    CHECK(hdf_device_count() == 0u, "reset 清描述槽");
    CHECK(hdf_host_count() == 0u, "reset 清 host 表");
    CHECK((uint32_t)g_release_calls > rel_before, "reset 前必须让设备走 release（否则静态池耗尽）");
    CHECK(hdf_device_get("/dev/fakeA") == NULL, "reset 后取不到");

    if (g_fail == 0) { printf("registry: 全部通过\n"); return 0; }
    printf("registry: %d 项失败\n", g_fail);
    return 1;
}
