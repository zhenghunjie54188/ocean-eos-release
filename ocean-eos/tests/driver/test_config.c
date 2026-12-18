/*
 * test_config.c —— 板级静态表校验（driver/framework/core/config）
 *
 * 生成器只管语法与字段，跨条目约束（路径重复、档位越界）在这里兜。
 * 用例的重点不是"能过"，而是**该拒的必须拒**：校验器放过一个重复路径，
 * 表现是启动后按路径查设备静默拿到第一个，比启动失败难查得多。
 */

#include <stdio.h>

#include "driver_config.h"

static int g_fail;

#define CHECK(c, m) do {                                                        \
    if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, (m)); g_fail++; } \
} while (0)

static const hdf_device_desc_t GOOD[] = {
    { .path = "/dev/gpio0", .driver = "gpio_pin", .role = "gpio.led",
      .init_level = HDF_INIT_CONTROLLER, .required = 1 },
    { .path = "/dev/i2c0", .driver = "i2c_bus",
      .init_level = HDF_INIT_CONTROLLER },
    { .path = "/dev/i2c0/sht30@0x44", .driver = "sht30", .bus = "i2c0",
      .role = "sensor.temp", .bus_addr = 0x44, .init_level = HDF_INIT_DEVICE },
};

int main(void)
{
    hdf_config_report_t r;

    CHECK(hdf_config_validate(GOOD, 3, &r) == HDF_OK, "合法表应通过");
    CHECK(r.devices == 3 && r.errors == 0, "计数正确");

    /* 重复路径 */
    hdf_device_desc_t dup[2];
    dup[0] = GOOD[0];
    dup[1] = GOOD[0];
    CHECK(hdf_config_validate(dup, 2, &r) == HDF_E_INVAL, "重复路径必须拒");
    CHECK(r.errors == 1, "只记一条错误");

    /* 档位越界 */
    hdf_device_desc_t lvl = GOOD[0];
    lvl.init_level = (uint8_t)(HDF_INIT_MAX + 1u);
    CHECK(hdf_config_validate(&lvl, 1, &r) == HDF_E_INVAL, "init_level 越界必须拒");

    /* required 只允许 0/1 */
    hdf_device_desc_t req = GOOD[0];
    req.required = 2u;
    CHECK(hdf_config_validate(&req, 1, &r) == HDF_E_INVAL, "required=2 必须拒");

    /* 空表 */
    CHECK(hdf_config_validate(NULL, 0, &r) == HDF_E_INVAL, "空表必须拒");

    if (g_fail == 0) { printf("config: 全部通过\n"); return 0; }
    printf("config: %d 项失败\n", g_fail);
    return 1;
}
