# 测试入口
#
# 目标：
#   eos_test  —— OSAL 端口一致性（S0b 起）
#   hdf_test  —— HDF 设备树/驱动/服务链路（S1a 起）
#
# 规则：文件存在才生成目标，避免"测试还没写"时构建失败。
#
# ── 目录分层（2026-12-12 起，见 docs/architecture/12-分层测试规划.md）──
#   tests/svc/   系统服务层：samgr / ipc / dist / dist_link
#                判据只来自这些用例自身的输出，**不依赖 apps/demo 的启动日志**
#   tests/fnd/   Foundation 横切契约：生命周期、能力位、容量、组件服务登记
#   tests/<组件>/ 组件自测（log / kv / fs / net / ota / proto）
#   tests/hdf/ tests/driver/ 设备层
#   apps/demo 的 `--ticks` 冒烟是**应用层**测试，不属于上面任何一层；
#   它验的是"应用能跑起来"，不能拿来当系统服务层的证据 —— 那会用
#   "端到端碰巧跑通"掩盖"服务管理器本身的编排错了"。
#
# V0.3 W2：再叠一条——组件/外设类被裁掉时不生成对应用例。
# 为什么必须按组件裁剪用例：关掉 fs 后 fs_test 仍会被生成，然后死在链接期，
# 报的是 "undefined reference to fs_open"，看着像代码坏了，其实是裁剪副作用。
#
# V0.4 W2：判据换成 EOS_RESOLVED_COMPONENTS（resolve 算出的闭包），不再看
# 缓存变量——「闭包里没有」和「不编」现在是同一件事，用例不会跑在一个不存在的
# 组件上。HDF 外设类仍用 EOS_HDF_CLASS_LIST（那是组件内参数，不是选组件）。
function(eos_is_enabled out_var value list_var)
    if(NOT ${list_var})
        set(${out_var} TRUE  PARENT_SCOPE)
    elseif("${value}" IN_LIST ${list_var})
        set(${out_var} TRUE  PARENT_SCOPE)
    else()
        set(${out_var} FALSE PARENT_SCOPE)
    endif()
endfunction()

# 组件闭包判定：只在 resolve 的闭包里生成用例
function(eos_comp_enabled out_var name)
    if("${name}" IN_LIST EOS_RESOLVED_COMPONENTS)
        set(${out_var} TRUE  PARENT_SCOPE)
    else()
        set(${out_var} FALSE PARENT_SCOPE)
    endif()
endfunction()

# ─────────── OSAL 一致性 ───────────
set(OSAL_CONF_TEST ${CMAKE_CURRENT_SOURCE_DIR}/osal_conformance/test_osal.c)

if(EXISTS ${OSAL_CONF_TEST})
    if(OS_TARGET STREQUAL "freertos_posix")
        # 真实内核下"用例不能直接跑在 main() 里"——调度器没启动，任务不会运行。
        # 做法：给**用例文件单独**改 main 的名字，再接上 posix_main.c 提供的
        # 真 main()（建任务 → 启调度器 → 在任务里跑同一份用例）。
        # 注意必须按文件设置：若用 target 级 -Dmain=...，posix_main.c 的 main
        # 也会被改名，结果是没有入口的链接错误。
        add_executable(eos_test ${OSAL_CONF_TEST}
                                ${CMAKE_CURRENT_SOURCE_DIR}/osal_conformance/posix_main.c)
        set_source_files_properties(${OSAL_CONF_TEST} PROPERTIES
            COMPILE_DEFINITIONS "main=eos_conformance_run")
        set(EOS_TEST_KIND "osal_conformance@freertos_posix")
    else()
        add_executable(eos_test ${OSAL_CONF_TEST})
        set(EOS_TEST_KIND "osal_conformance")
    endif()
else()
    add_executable(eos_test ${CMAKE_CURRENT_SOURCE_DIR}/smoke_main.c)
    set(EOS_TEST_KIND "smoke")
endif()
target_link_libraries(eos_test PRIVATE eos_kernel)
target_include_directories(eos_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME eos_test COMMAND eos_test)
# 真实内核下用例含 vTaskDelay，10 项要跑几秒；超时给足但不要无限等
# （必须在 add_test 之后设，否则 CMake 配置期直接报错）
set_tests_properties(eos_test PROPERTIES TIMEOUT 120)
message(STATUS "eos_test: ${EOS_TEST_KIND}")

# ─────────── 其余用例：仅 native ───────────
# freertos_posix（T1）只回答"端口一致性 10 项能不能绿"。HDF/Foundation/组件
# 用例里有大量"线程即 pthread、创建即运行"的隐含假设，在真实内核下需逐条复审，
# 不在本轮范围。宁可少跑，也不要跑出一堆无意义红灯。
if(NOT OS_TARGET STREQUAL "freertos_posix")

# ─────────── 性能基线（V0.9 / V9-4 L-4）───────────
# native：上下文切换耗时 / tick 抖动（boot t_ms 由 eos_app 启动日志提供）
set(PERF_TEST ${CMAKE_CURRENT_SOURCE_DIR}/perf/test_perf.c)
if(EXISTS ${PERF_TEST})
    add_executable(perf_test ${PERF_TEST})
    target_link_libraries(perf_test PRIVATE eos_kernel)
    add_test(NAME perf_test COMMAND perf_test)
    set_tests_properties(perf_test PROPERTIES TIMEOUT 60)
    message(STATUS "perf_test: 性能基线采集（native）")
endif()

# ─────────── HDF 链路 ───────────
set(HDF_TEST ${CMAKE_CURRENT_SOURCE_DIR}/hdf/test_hdf_led.c)

eos_is_enabled(EOS_HAVE_GPIO gpio EOS_HDF_CLASS_LIST)
if(EXISTS ${HDF_TEST} AND TARGET eos_driver AND EOS_HAVE_GPIO)
    add_executable(hdf_test ${HDF_TEST})
    target_link_libraries(hdf_test PRIVATE eos_driver)
    # 测试要遍历设备池并直接读引脚电平，故可见内部头（见 hdf_internal.h 顶部规则）
    target_include_directories(hdf_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME hdf_test COMMAND hdf_test)
    message(STATUS "hdf_test: hdf")
endif()

# ─────────── HDF 逻辑 Host（V0.4 W3）───────────
set(HDF_HOST_TEST ${CMAKE_CURRENT_SOURCE_DIR}/hdf/test_hdf_host.c)

eos_is_enabled(EOS_HAVE_HOST_GPIO gpio EOS_HDF_CLASS_LIST)
if(EXISTS ${HDF_HOST_TEST} AND TARGET eos_driver AND EOS_HAVE_HOST_GPIO)
    add_executable(hdf_host_test ${HDF_HOST_TEST})
    target_link_libraries(hdf_host_test PRIVATE eos_driver)
    target_include_directories(hdf_host_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME hdf_host_test COMMAND hdf_host_test)
    message(STATUS "hdf_host_test: Host 聚合 + policy")
endif()

# ─────────── Foundation（S1b）───────────
# 这份用例覆盖的是**整个 Foundation**：event / config / task（runtime 集）与
# devmgr（hardware 集）都在里面。裁掉任一个集，它就会在链接期死在对应符号上 ——
# 那是"用例依赖了已裁能力"，不是代码坏了。所以按集条件生成，而不是让它红。
set(FND_TEST ${CMAKE_CURRENT_SOURCE_DIR}/fnd/test_foundation.c)

if(EXISTS ${FND_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_RUNTIME AND EOS_SUBSYS_HARDWARE)
    add_executable(fnd_test ${FND_TEST})
    target_link_libraries(fnd_test PRIVATE eos_fnd)
    add_test(NAME fnd_test COMMAND fnd_test)
    message(STATUS "fnd_test: foundation")
elseif(EXISTS ${FND_TEST})
    message(STATUS "fnd_test: 跳过（需要 runtime + hardware 集）")
endif()

# ─────────── 容量上限压测（T4 / G5）───────────
# 断言的是"到上限时返回明确错误 + 不破坏已有条目 + 释放后槽位回来"，
# 不是"能撑多少"。上限值全部取自源码常量（FND_TASK_MAX / HDF_MAX_DEVICES 等）。
# 依赖 runtime 集：任务表与事件订阅表都在里面。
set(CAPACITY_TEST ${CMAKE_CURRENT_SOURCE_DIR}/fnd/test_capacity.c)

if(EXISTS ${CAPACITY_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_RUNTIME)
    add_executable(capacity_test ${CAPACITY_TEST})
    target_link_libraries(capacity_test PRIVATE eos_fnd)
    # 要读 HDF_MAX_DEVICES：容量必须来自源码，不能在用例里抄数字
    target_include_directories(capacity_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME capacity_test COMMAND capacity_test)
    # 用例里会 create 6 个常驻任务的线程，正常情况下 1 s 内跑完
    set_tests_properties(capacity_test PROPERTIES TIMEOUT 60)
    message(STATUS "capacity_test: 容量上限（5 项）")
elseif(EXISTS ${CAPACITY_TEST})
    message(STATUS "capacity_test: 跳过（需要 runtime 集）")
endif()

# dist：没有第二个节点时用回环链路验证帧编解码 / LWW / 触发派发
# 只有启用 enhanced 集才生成：dist.c 不编时，这个用例会在链接期死在 dist_* 上，
# 报错看着像"代码坏了"，其实是裁剪副作用。
set(DIST_TEST ${CMAKE_CURRENT_SOURCE_DIR}/svc/test_dist.c)

if(EXISTS ${DIST_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_ENHANCED)
    add_executable(dist_test ${DIST_TEST})
    target_link_libraries(dist_test PRIVATE eos_fnd)
    add_test(NAME dist_test COMMAND dist_test)
    set_tests_properties(dist_test PROPERTIES TIMEOUT 30)
    message(STATUS "dist_test: 分布式子系统")
elseif(EXISTS ${DIST_TEST} AND NOT EOS_SUBSYS_ENHANCED)
    message(STATUS "dist_test: 跳过（enhanced 集已裁掉）")
endif()

# dist_link：帧流层（分帧 / CRC / 噪声重同步）。与 dist_test 一样属 enhanced 集。
# 单独一份用例而不是并进 dist_test：分帧的故障形态（粘包/断包/误同步）与
# LWW 的故障形态完全无关，混在一起时一个失败会遮住另一个。
set(DIST_LINK_TEST ${CMAKE_CURRENT_SOURCE_DIR}/svc/test_dist_link.c)

if(EXISTS ${DIST_LINK_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_ENHANCED)
    add_executable(dist_link_test ${DIST_LINK_TEST})
    target_link_libraries(dist_link_test PRIVATE eos_fnd)
    add_test(NAME dist_link_test COMMAND dist_link_test)
    set_tests_properties(dist_link_test PROPERTIES TIMEOUT 30)
    message(STATUS "dist_link_test: 分布式帧流层")
endif()

# ─────────── 系统服务层（V0.7）───────────
# SAMGR 在 V0.7.0 还没有正式使用方（组件仍走 fnd_service 兼容层），
# 所以这份用例是它唯一的验证入口：编排 / 生命周期 / 依赖 / 重启限次
# 如果在 V0.7.1 之前不跑，这四块逻辑就是"没被执行过的代码"。
set(SAMGR_TEST ${CMAKE_CURRENT_SOURCE_DIR}/svc/test_samgr.c)

if(EXISTS ${SAMGR_TEST} AND TARGET eos_fnd)
    add_executable(samgr_test ${SAMGR_TEST})
    target_link_libraries(samgr_test PRIVATE eos_fnd)
    add_test(NAME samgr_test COMMAND samgr_test)
    set_tests_properties(samgr_test PROPERTIES TIMEOUT 30)
    message(STATUS "samgr_test: 系统服务层（SAMGR）")
endif()

# ipc：通信子系统。ipc-local 是 samgr_get 的收口，ipc-msg 只有结构与注入点。
# 单独一份而不是并进 samgr_test：两者验证的是不同契约（注入/序号/截断 vs
# 状态机/编排），混在一起时一个失败会遮住另一个。
set(IPC_TEST ${CMAKE_CURRENT_SOURCE_DIR}/svc/test_ipc.c)

if(EXISTS ${IPC_TEST} AND TARGET eos_fnd)
    add_executable(ipc_test ${IPC_TEST})
    target_link_libraries(ipc_test PRIVATE eos_fnd)
    add_test(NAME ipc_test COMMAND ipc_test)
    set_tests_properties(ipc_test PROPERTIES TIMEOUT 30)
    message(STATUS "ipc_test: 通信子系统（ipc-local + ipc-msg）")
endif()

# ─────────── 组件（S3 起）───────────
set(PROTO_TEST ${CMAKE_CURRENT_SOURCE_DIR}/proto/test_proto.c)

eos_comp_enabled(EOS_HAVE_PROTO proto)
if(EXISTS ${PROTO_TEST} AND TARGET eos_components AND EOS_HAVE_PROTO)
    add_executable(proto_test ${PROTO_TEST})
    target_link_libraries(proto_test PRIVATE eos_components)
    add_test(NAME proto_test COMMAND proto_test)
    message(STATUS "proto_test: components")
endif()

set(LOG_TEST ${CMAKE_CURRENT_SOURCE_DIR}/log/test_log.c)
eos_comp_enabled(EOS_HAVE_LOG log)
if(EXISTS ${LOG_TEST} AND TARGET eos_components AND EOS_HAVE_LOG)
    add_executable(log_test ${LOG_TEST})
    target_link_libraries(log_test PRIVATE eos_components)
    add_test(NAME log_test COMMAND log_test)
    message(STATUS "log_test: components")
endif()

set(KV_TEST ${CMAKE_CURRENT_SOURCE_DIR}/kv/test_kv.c)
eos_comp_enabled(EOS_HAVE_KV kv)
if(EXISTS ${KV_TEST} AND TARGET eos_components AND EOS_HAVE_KV)
    add_executable(kv_test ${KV_TEST})
    target_link_libraries(kv_test PRIVATE eos_components eos_driver)
    # 测试要用 host flash 的失败注入，故可见 HDF 内部头
    target_include_directories(kv_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME kv_test COMMAND kv_test)
    message(STATUS "kv_test: components")
endif()

# ─────────── 中断注册（S2c 前必需）───────────
set(HDF_IRQ_TEST ${CMAKE_CURRENT_SOURCE_DIR}/hdf/test_irq.c)
if(EXISTS ${HDF_IRQ_TEST} AND TARGET eos_driver)
    add_executable(hdf_irq_test ${HDF_IRQ_TEST})
    target_link_libraries(hdf_irq_test PRIVATE eos_driver)
    add_test(NAME hdf_irq_test COMMAND hdf_irq_test)
    message(STATUS "hdf_irq_test: hdf")
endif()

# ─────────── 能力查询 ───────────
set(CAP_TEST ${CMAKE_CURRENT_SOURCE_DIR}/fnd/test_cap.c)
if(EXISTS ${CAP_TEST} AND TARGET eos_fnd)
    add_executable(cap_test ${CAP_TEST})
    target_link_libraries(cap_test PRIVATE eos_fnd)
    add_test(NAME cap_test COMMAND cap_test)
    message(STATUS "cap_test: foundation")
endif()

set(HDF_I2C_TEST ${CMAKE_CURRENT_SOURCE_DIR}/hdf/test_i2c_sht30.c)
eos_is_enabled(EOS_HAVE_I2C i2c EOS_HDF_CLASS_LIST)
if(EXISTS ${HDF_I2C_TEST} AND TARGET eos_driver AND EOS_HAVE_I2C)
    add_executable(hdf_i2c_test ${HDF_I2C_TEST})
    target_link_libraries(hdf_i2c_test PRIVATE eos_driver m)
    target_include_directories(hdf_i2c_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME hdf_i2c_test COMMAND hdf_i2c_test)
    message(STATUS "hdf_i2c_test: hdf")
endif()

# ─────────── 组件 net（V0.2 / W3）───────────
set(NET_TEST ${CMAKE_CURRENT_SOURCE_DIR}/net/test_net.c)
eos_comp_enabled(EOS_HAVE_NET net)
if(EXISTS ${NET_TEST} AND TARGET eos_components AND TARGET eos_lwip AND EOS_HAVE_NET)
    add_executable(net_test ${NET_TEST})
    target_link_libraries(net_test PRIVATE eos_components)
    add_test(NAME net_test COMMAND net_test)
    # 回环收发要等协议栈线程，给足超时但不要无限等
    set_tests_properties(net_test PROPERTIES TIMEOUT 60)
    message(STATUS "net_test: components")
endif()

# ─────────── 组件 fs（V0.2 / W2）───────────
set(FS_TEST ${CMAKE_CURRENT_SOURCE_DIR}/fs/test_fs.c)
eos_comp_enabled(EOS_HAVE_FS fs)
if(EXISTS ${FS_TEST} AND TARGET eos_components AND EOS_HAVE_FS)
    add_executable(fs_test ${FS_TEST})
    target_link_libraries(fs_test PRIVATE eos_components eos_driver)
    # 要用 host flash 的失败注入构造"掉电"场景，故可见 HDF 内部头
    target_include_directories(fs_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME fs_test COMMAND fs_test)
    set_tests_properties(fs_test PROPERTIES TIMEOUT 60)
    message(STATUS "fs_test: components")
endif()

# ─────────── 组件 ota（V0.2 / W4）───────────
set(OTA_TEST ${CMAKE_CURRENT_SOURCE_DIR}/ota/test_ota.c)
eos_comp_enabled(EOS_HAVE_OTA ota)
if(EXISTS ${OTA_TEST} AND TARGET eos_components AND EOS_HAVE_OTA)
    add_executable(ota_test ${OTA_TEST})
    target_link_libraries(ota_test PRIVATE eos_components eos_driver)
    target_include_directories(ota_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME ota_test COMMAND ota_test)
    set_tests_properties(ota_test PROPERTIES TIMEOUT 60)
    message(STATUS "ota_test: components")
endif()

# ─────────── 更新清单 / 签名 / 版本规则 / native 仿真（V0.9 / V9-31…V9-33）───────────
# 与 C 侧 ota_test（A/B 槽 host-flash 仿真 + 回滚）互补：这里覆盖清单结构/签名/防降级/
# native 文件后端状态机（Python 自测，不依赖编译产物；缺 Python 时跳过）。
set(OTA_TOOL ${CMAKE_SOURCE_DIR}/tools/ota_tool.py)
if(EXISTS ${OTA_TOOL} AND Python3_EXECUTABLE)
    add_test(NAME ota_manifest_test COMMAND ${Python3_EXECUTABLE} ${OTA_TOOL} selftest)
    set_tests_properties(ota_manifest_test PROPERTIES TIMEOUT 60)
    message(STATUS "ota_manifest_test: 更新清单/签名/版本规则（ota_tool.py selftest）")
endif()

# ─────────── 外设框架（V0.2 / W1）───────────
# 6 类外设 × 2 后端（真实后端 + mock/故障注入）。目标按"文件存在才建"，
# 与上面的规则一致，避免某个文件删掉后整棵构建挂住。

# 每个条目 = 目标名:源文件:所属外设类（none = 恒建，如 bus 属核心不属某一类）
foreach(pair
        "hdf_bus_test:test_hdf_bus.c:none"
        "hdf_uart_test:test_hdf_uart.c:uart"
        "hdf_spi_test:test_hdf_spi.c:spi"
        "hdf_pwm_test:test_hdf_pwm.c:pwm"
        "hdf_adc_test:test_hdf_adc.c:adc"
        "hdf_mock_test:test_hdf_mock.c:none")
    string(REPLACE ":" ";" parts "${pair}")
    list(GET parts 0 tgt)
    list(GET parts 1 src)
    list(GET parts 2 cls)
    if(cls STREQUAL "none")
        set(keep TRUE)
    else()
        eos_is_enabled(keep ${cls} EOS_HDF_CLASS_LIST)
    endif()
    set(path ${CMAKE_CURRENT_SOURCE_DIR}/hdf/${src})
    if(EXISTS ${path} AND TARGET eos_driver AND keep)
        add_executable(${tgt} ${path})
        target_link_libraries(${tgt} PRIVATE eos_driver)
        target_include_directories(${tgt} PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
        add_test(NAME ${tgt} COMMAND ${tgt})
        set_tests_properties(${tgt} PROPERTIES TIMEOUT 60)
        message(STATUS "${tgt}: 外设框架")
    endif()
endforeach()

# ─────────── 阶段性体检（tools/exam.sh）───────────
# 与门禁用例分开：体检是"定期全身体检"（压力/泄漏/随机掉电），
# 不是每次提交都跑的回归。命名统一 exam_ 前缀，便于 `ctest -R exam_`。
set(EXAM_OSAL ${CMAKE_CURRENT_SOURCE_DIR}/exam/test_exam_osal.c)
if(EXISTS ${EXAM_OSAL} AND TARGET eos_kernel)
    add_executable(exam_osal_stress ${EXAM_OSAL})
    target_link_libraries(exam_osal_stress PRIVATE eos_kernel)
    add_test(NAME exam_osal_stress COMMAND exam_osal_stress)
    set_tests_properties(exam_osal_stress PROPERTIES TIMEOUT 180)
    message(STATUS "exam_osal_stress: 阶段性体检")
endif()

set(EXAM_PERSIST ${CMAKE_CURRENT_SOURCE_DIR}/exam/test_exam_persist.c)
# I1 用 fs、I2 用 ota：两者少一个，这条用例就没有意义（它会 include 两个头）
if(EXISTS ${EXAM_PERSIST} AND TARGET eos_components AND EOS_HAVE_FS AND EOS_HAVE_OTA)
    add_executable(exam_persist_stress ${EXAM_PERSIST})
    target_link_libraries(exam_persist_stress PRIVATE eos_components eos_driver)
    target_include_directories(exam_persist_stress PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME exam_persist_stress COMMAND exam_persist_stress)
    set_tests_properties(exam_persist_stress PROPERTIES TIMEOUT 240)
    message(STATUS "exam_persist_stress: 阶段性体检")
endif()

set(EXAM_NET ${CMAKE_CURRENT_SOURCE_DIR}/exam/test_exam_net.c)
if(EXISTS ${EXAM_NET} AND TARGET eos_components AND TARGET eos_lwip AND EOS_HAVE_NET)
    add_executable(exam_net_stress ${EXAM_NET})
    target_link_libraries(exam_net_stress PRIVATE eos_components)
    add_test(NAME exam_net_stress COMMAND exam_net_stress)
    set_tests_properties(exam_net_stress PROPERTIES TIMEOUT 180)
    message(STATUS "exam_net_stress: 阶段性体检")
endif()

# ─────────── 内核扩展与支撑（V0.5 W3）───────────
# ext/（diag/trace/cpup/backtrace）+ utils + support/security 一次跑完。
# 这是唯一"跨部件"的用例：它们共用同一套静态对象（故障现场/事件环），
# 分四个目标跑只会让链接期重复定义变成日常噪音。
set(KEXT_TEST ${CMAKE_CURRENT_SOURCE_DIR}/kernel/test_ext.c)
if(EXISTS ${KEXT_TEST} AND TARGET eos_kernel
   AND EOS_KCOMP_DIAG AND EOS_KCOMP_TRACE AND EOS_KCOMP_CPUP AND EOS_KCOMP_BACKTRACE)
    add_executable(ext_test ${KEXT_TEST})
    target_link_libraries(ext_test PRIVATE eos_kernel)
    add_test(NAME ext_test COMMAND ext_test)
    set_tests_properties(ext_test PROPERTIES TIMEOUT 60)
    message(STATUS "ext_test: 内核扩展（diag/trace/cpup/backtrace）")
elseif(EXISTS ${KEXT_TEST})
    message(STATUS "ext_test: 跳过（需 EOS_KCOMP_DIAG/TRACE/CPUP/BACKTRACE 全开）")
endif()

# ─────────── 驱动侧 OSAL 双后端一致性（V0.5 W2 / D-V5-19）───────────
# 同一份断言编两遍：
#   drv_osal_test     —— 链 eos_driver，后端是原生（随 OS_TARGET）
#   drv_osal_kal_test —— 只链 eos_kernel + kal 后端，证明"兜底后端语义一致"
set(DRV_OSAL_TEST ${CMAKE_CURRENT_SOURCE_DIR}/driver/test_drv_osal.c)
if(EXISTS ${DRV_OSAL_TEST} AND TARGET eos_driver)
    add_executable(drv_osal_test ${DRV_OSAL_TEST})
    target_link_libraries(drv_osal_test PRIVATE eos_driver)
    add_test(NAME drv_osal_test COMMAND drv_osal_test)
    message(STATUS "drv_osal_test: 驱动侧 OSAL（eos_driver 的后端 = ${EOS_DRV_OSAL_BACKEND}）")

    # KAL 后端是头文件内联：带上宏即可，不需要额外 .c（见 adapter/osal/kal/README.md）。
    # 刻意不链 eos_driver：否则会把原生后端一起带进来，两个 drv_osal_* 符号冲突，
    # 这个用例就变成"验原生后端第二次"。
    add_executable(drv_osal_kal_test ${DRV_OSAL_TEST})
    target_compile_definitions(drv_osal_kal_test PRIVATE DRV_OSAL_BACKEND_KAL=1)
    target_include_directories(drv_osal_kal_test PRIVATE
        ${CMAKE_SOURCE_DIR}/driver/adapter/osal/include)
    target_link_libraries(drv_osal_kal_test PRIVATE eos_kernel)
    add_test(NAME drv_osal_kal_test COMMAND drv_osal_kal_test)
    message(STATUS "drv_osal_kal_test: 驱动侧 OSAL（KAL 后端）")
endif()

# ─────────── 框架小工具（环形缓冲 / 有界字符串）───────────
set(DRV_UTIL_TEST ${CMAKE_CURRENT_SOURCE_DIR}/driver/test_fw_utils.c)
if(EXISTS ${DRV_UTIL_TEST} AND TARGET eos_driver)
    add_executable(fw_utils_test ${DRV_UTIL_TEST})
    target_link_libraries(fw_utils_test PRIVATE eos_driver)
    add_test(NAME fw_utils_test COMMAND fw_utils_test)
    message(STATUS "fw_utils_test: 环形缓冲 / 有界字符串")
endif()

# ─────────── 注册表三分语义（V0.5 W2：registry.c 拆成三份）───────────
# 拆文件最容易"语义悄悄变了"：回滚漏一半、reset 少清一张表、probe 拿不到归属 host。
# 这条用例按表断言，不经总线与寄存器。
set(DRV_REG_TEST ${CMAKE_CURRENT_SOURCE_DIR}/driver/test_registry.c)
if(EXISTS ${DRV_REG_TEST} AND TARGET eos_driver)
    add_executable(registry_test ${DRV_REG_TEST})
    target_link_libraries(registry_test PRIVATE eos_driver)
    target_include_directories(registry_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME registry_test COMMAND registry_test)
    message(STATUS "registry_test: 注册表三分语义")
endif()

# ─────────── 板级配置校验（V0.5 W2）───────────
set(DRV_CONFIG_TEST ${CMAKE_CURRENT_SOURCE_DIR}/driver/test_config.c)
if(EXISTS ${DRV_CONFIG_TEST} AND TARGET eos_driver)
    add_executable(config_test ${DRV_CONFIG_TEST})
    target_link_libraries(config_test PRIVATE eos_driver)
    add_test(NAME config_test COMMAND config_test)
    message(STATUS "config_test: 板级静态表校验")
endif()

# ─────────── Flash 归位四层（V0.6 / D-V6-06）───────────
# flash 不参与 EOS_HDF_CLASSES 按类裁剪（它随 storage 组件走），core 恒编进
# eos_driver；host 版 LL 只在 native/freertos_posix（controller/host 被收进
# EOS_CTRL_DIR）。故这两个用例 native 恒建，与 EOS_HDF_CLASSES 无关。
set(HDF_FLASH_TEST ${CMAKE_CURRENT_SOURCE_DIR}/hdf/test_hdf_flash.c)
if(EXISTS ${HDF_FLASH_TEST} AND TARGET eos_driver)
    add_executable(hdf_flash_test ${HDF_FLASH_TEST})
    target_link_libraries(hdf_flash_test PRIVATE eos_driver)
    target_include_directories(hdf_flash_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME hdf_flash_test COMMAND hdf_flash_test)
    message(STATUS "hdf_flash_test: Flash HDI 链路")
endif()

set(FLASH_LL_TEST ${CMAKE_CURRENT_SOURCE_DIR}/driver/test_flash_ll.c)
if(EXISTS ${FLASH_LL_TEST} AND TARGET eos_driver)
    add_executable(flash_ll_test ${FLASH_LL_TEST})
    target_link_libraries(flash_ll_test PRIVATE eos_driver)
    target_include_directories(flash_ll_test PRIVATE ${CMAKE_SOURCE_DIR}/driver/framework/core)
    add_test(NAME flash_ll_test COMMAND flash_ll_test)
    message(STATUS "flash_ll_test: Flash LL 一致性断言")
endif()

# ─────────── 应用编程模型（V0.6 / W7）───────────
# fnd_app_get 委托 fnd_devmgr_get_role —— 裁掉 hardware 集时那个符号不存在。
set(APP_MODEL_TEST ${CMAKE_CURRENT_SOURCE_DIR}/fnd/test_app_model.c)
if(EXISTS ${APP_MODEL_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_HARDWARE)
    add_executable(app_model_test ${APP_MODEL_TEST})
    target_link_libraries(app_model_test PRIVATE eos_fnd)
    add_test(NAME app_model_test COMMAND app_model_test)
    message(STATUS "app_model_test: 应用编程模型")
elseif(EXISTS ${APP_MODEL_TEST})
    message(STATUS "app_model_test: 跳过（需要 hardware 集）")
endif()

# ─────────── 组件服务总线登记（V0.6 / W6）───────────
# 用例 include 了 log.h 与 proto.h，必须两个组件都被选才建（native-min 只选 kv+log，
# proto 被裁掉时 proto.h 不在 include 路径，无条件建会编译失败）。
set(COMP_SVC_TEST ${CMAKE_CURRENT_SOURCE_DIR}/fnd/test_component_svc.c)
eos_comp_enabled(EOS_HAVE_LOG log)
eos_comp_enabled(EOS_HAVE_PROTO proto)
if(EXISTS ${COMP_SVC_TEST} AND TARGET eos_components AND TARGET eos_fnd
   AND EOS_HAVE_LOG AND EOS_HAVE_PROTO)
    add_executable(comp_svc_test ${COMP_SVC_TEST})
    target_link_libraries(comp_svc_test PRIVATE eos_components eos_fnd)
    # config_components.h 是 resolve_components.py 生成到 build/<preset>/gen/ 的，
    # 不在任何组件的 include 目录里。不加这一行，本用例永远编不过（GCC 报
    # "config_components.h: No such file or directory"）—— 之前只在 native-min 上
    # 暴露不到，是因为 min 裁掉了 proto、整个目标压根不建。
    target_include_directories(comp_svc_test PRIVATE ${EOS_GEN_DIR})
    add_test(NAME comp_svc_test COMMAND comp_svc_test)
    message(STATUS "comp_svc_test: 组件服务总线登记")
endif()

# ─────────── 业务框架层（V0.8：want / launcher / ctx / svc）───────────
# 仅在 eos_framework 目标存在时生成（EOS_FRAMEWORK 跟随 EOS_APP_DEMO；min 档关）。
if(TARGET eos_framework AND TARGET eos_fnd)
    foreach(pair
            "want_test:framework/test_want.c"
            "launcher_test:framework/test_launcher.c"
            "ctx_test:framework/test_ctx.c"
            "svc_test:framework/test_svc.c")
        string(REPLACE ":" ";" parts "${pair}")
        list(GET parts 0 tgt)
        list(GET parts 1 src)
        set(path ${CMAKE_CURRENT_SOURCE_DIR}/${src})
        if(EXISTS ${path})
            add_executable(${tgt} ${path})
            target_link_libraries(${tgt} PRIVATE eos_framework)
            add_test(NAME ${tgt} COMMAND ${tgt})
            set_tests_properties(${tgt} PROPERTIES TIMEOUT 30)
            message(STATUS "${tgt}: 业务框架层（${src}）")
        endif()
    endforeach()
endif()

# ─────────── 安全：解析器逆向/边界用例（V0.9 / V9-21）───────────
# 覆盖 proto/dist/want/kv/fnd_config/log 六个不可信输入面；需要 framework + proto + kv + log
# + enhanced 集（dist）。裁剪档缺任一项时跳过（不是失败：被裁掉的能力没有解析面要测）。
set(PARSER_FUZZ_TEST ${CMAKE_CURRENT_SOURCE_DIR}/security/test_parser_fuzz.c)
eos_comp_enabled(EOS_HAVE_PROTO proto)
eos_comp_enabled(EOS_HAVE_KV kv)
eos_comp_enabled(EOS_HAVE_LOG log)
if(EXISTS ${PARSER_FUZZ_TEST} AND TARGET eos_framework AND TARGET eos_components
   AND EOS_HAVE_PROTO AND EOS_HAVE_KV AND EOS_HAVE_LOG AND EOS_SUBSYS_ENHANCED)
    add_executable(parser_fuzz_test ${PARSER_FUZZ_TEST})
    target_link_libraries(parser_fuzz_test PRIVATE eos_components eos_framework)
    add_test(NAME parser_fuzz_test COMMAND parser_fuzz_test)
    set_tests_properties(parser_fuzz_test PROPERTIES TIMEOUT 60)
    message(STATUS "parser_fuzz_test: 解析器逆向/边界（V9-21）")
elseif(EXISTS ${PARSER_FUZZ_TEST})
    message(STATUS "parser_fuzz_test: 跳过（需要 framework + proto + kv + log + enhanced）")
endif()

# ─────────── 三子系统（V0.8：sensor = hardware；gui / audio = enhanced）───────────
set(SENSOR_TEST ${CMAKE_CURRENT_SOURCE_DIR}/framework/test_sensor.c)
if(EXISTS ${SENSOR_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_HARDWARE AND EOS_SUBSYS_RUNTIME)
    add_executable(sensor_test ${SENSOR_TEST})
    target_link_libraries(sensor_test PRIVATE eos_fnd)
    add_test(NAME sensor_test COMMAND sensor_test)
    set_tests_properties(sensor_test PROPERTIES TIMEOUT 30)
    message(STATUS "sensor_test: 传感器子系统（hardware）")
elseif(EXISTS ${SENSOR_TEST})
    message(STATUS "sensor_test: 跳过（需要 hardware + runtime 集）")
endif()

set(GUI_TEST ${CMAKE_CURRENT_SOURCE_DIR}/framework/test_gui.c)
if(EXISTS ${GUI_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_HARDWARE AND EOS_SUBSYS_ENHANCED)
    add_executable(gui_test ${GUI_TEST})
    target_link_libraries(gui_test PRIVATE eos_fnd)
    add_test(NAME gui_test COMMAND gui_test)
    set_tests_properties(gui_test PROPERTIES TIMEOUT 30)
    message(STATUS "gui_test: 图形子系统（enhanced）")
elseif(EXISTS ${GUI_TEST})
    message(STATUS "gui_test: 跳过（需要 hardware + enhanced 集）")
endif()

set(AUDIO_TEST ${CMAKE_CURRENT_SOURCE_DIR}/framework/test_audio.c)
if(EXISTS ${AUDIO_TEST} AND TARGET eos_fnd AND EOS_SUBSYS_HARDWARE AND EOS_SUBSYS_ENHANCED)
    add_executable(audio_test ${AUDIO_TEST})
    target_link_libraries(audio_test PRIVATE eos_fnd m)
    add_test(NAME audio_test COMMAND audio_test)
    set_tests_properties(audio_test PROPERTIES TIMEOUT 30)
    message(STATUS "audio_test: 音频子系统（enhanced + audio HDI）")
elseif(EXISTS ${AUDIO_TEST})
    message(STATUS "audio_test: 跳过（需要 hardware + enhanced 集）")
endif()

# ─────────── 集成链路（V0.8 收尾：上层→下层 / 下层→上层，逐层留痕）───────────
# 依赖 framework（want/svc/launcher/ctx）+ sensor（hardware）+ timer/event（runtime）。
# 裁剪档关掉 framework（EOS_APP_DEMO=OFF）或硬件集时自动跳过。
foreach(pair
        "chain_down_test:integration/test_chain_down.c"
        "chain_up_test:integration/test_chain_up.c")
    string(REPLACE ":" ";" parts "${pair}")
    list(GET parts 0 tgt)
    list(GET parts 1 src)
    set(path ${CMAKE_CURRENT_SOURCE_DIR}/${src})
    if(EXISTS ${path} AND TARGET eos_framework AND TARGET eos_fnd
       AND EOS_SUBSYS_RUNTIME AND EOS_SUBSYS_HARDWARE)
        add_executable(${tgt} ${path})
        target_link_libraries(${tgt} PRIVATE eos_framework)
        add_test(NAME ${tgt} COMMAND ${tgt})
        set_tests_properties(${tgt} PROPERTIES TIMEOUT 30)
        message(STATUS "${tgt}: 集成链路（${src}）")
    elseif(EXISTS ${path})
        message(STATUS "${tgt}: 跳过（需要 framework + runtime + hardware 集）")
    endif()
endforeach()

endif()   # NOT OS_TARGET STREQUAL "freertos_posix"
