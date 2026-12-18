cmake_minimum_required(VERSION 3.20)

project(ocean_eos
        VERSION 1.0.0
        DESCRIPTION "OCEAN_eOS - embedded OS framework (kernel + driver subsystems)"
        LANGUAGES C ASM)

# ─────────────────────────── 可配置项 ───────────────────────────
# OS 后端。native / freertos（上板）/ freertos_posix（真实内核跑在 Linux 主机）
# V0.5：OS_TARGET 只决定「用哪个 rtos/<os>/ 实现 + 哪个 arch/<isa>」，不新增第二开关
set(OS_TARGET "native" CACHE STRING "OS backend: native | freertos | freertos_posix | zephyr")
set_property(CACHE OS_TARGET PROPERTY STRINGS native freertos freertos_posix zephyr)

# 板级描述。默认与 OS_TARGET=native 对齐：host（PC 模拟板）；
# 上板目标由 preset / eos build / -DBOARD= 显式传入（freertos → stm32f4ve-devebox）。
set(BOARD "host" CACHE STRING "board name under board/targets/")

# 驱动侧 OSAL 后端（D-V5-18）：auto = 有原生适配就用原生，否则转发 KAL
set(EOS_DRV_OSAL_BACKEND "auto" CACHE STRING "driver-side OSAL backend: auto | native | kal")
set_property(CACHE EOS_DRV_OSAL_BACKEND PROPERTY STRINGS auto native kal)

# V6-2 / T14 的 ARM 侧实证开关：编入 ISR 守卫自检 + 打开 FreeRTOS tick hook。
# 只用于验收变体（verify_all S4c），正常固件保持关。
set(EOS_ISR_GUARD_SELFTEST OFF CACHE BOOL "编入 ISR 守卫自检（QEMU 验收用，正常固件关闭）")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)          # gnu11：OS 头与 CMSIS 需要
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 源树内目录约定（V0.5：内核层 = 内核子系统 kernel/ + 驱动子系统 driver/）
set(EOS_KERNEL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/kernel)
set(EOS_DRIVER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/driver)
set(EOS_FND_DIR    ${CMAKE_CURRENT_SOURCE_DIR}/foundation)
set(EOS_COMP_DIR   ${CMAKE_CURRENT_SOURCE_DIR}/components)

# ─────────────────────────── 裁剪开关 ───────────────────────────
# 两类开关，别混：
#   ① 选哪些组件 → EOS_COMPONENTS_FILE（清单文件，唯一真值）
#   ② 选了之后配多大 → EOS_HDF_CLASSES / EOS_LWIP_POOL / EOS_LOG_RING_DEPTH / EOS_KV_MAX_ENTRIES
set(EOS_COMPONENTS_FILE "config/project.yaml" CACHE STRING
    "选配/配置载体（相对源码根）。V0.9 起单一载体 config/project.yaml；
     旧 config/components-*.yaml 仍兼容读取（两份都按 components: 段取闭包）")

# 系统服务层的子系统集（V0.7）。与 EOS_COMPONENTS_FILE 是**两个维度**，不要混：
#   EOS_COMPONENTS_FILE 选 components/ 下的组件（fs/kv/log/net/ota/proto…）
#   EOS_SUBSYSTEMS      选 foundation/src/ 下编进 eos_fnd 的子系统集
# 取值：all（默认）或集名逗号分隔（core-base,runtime,hardware,enhanced）。
# core-base 是 required=true，从列表里去掉会直接报错（不可裁）。
set(EOS_SUBSYSTEMS "all" CACHE STRING
    "启用的子系统集：all 或 core-base,runtime,hardware,enhanced 的组合")
set(EOS_HDF_CLASSES "" CACHE STRING "启用的外设类（gpio,uart,spi,i2c,pwm,adc；空=全部）")
set(EOS_LWIP_POOL "full" CACHE STRING "lwIP 池档：full | small")
set_property(CACHE EOS_LWIP_POOL PROPERTY STRINGS full small)
set(EOS_LOG_RING_DEPTH "" CACHE STRING "log 环深度（空=头文件默认 32）")
set(EOS_KV_MAX_ENTRIES "" CACHE STRING "kv 槽位数（空=头文件默认 16）")

# ── 应用 / 业务框架层开关（V0.8）──
# EOS_FRAMEWORK 跟随 apps（EOS_APP_DEMO）：min 档关 demo 时默认不带业务框架层。
# 声明在这里而不是 L5：cmake/freertos.cmake 在更早处被 include，需要看见这两个开关。
option(EOS_APP_DEMO "编入演示应用（apps/demo）" ON)
if(EOS_APP_DEMO)
    set(_EOS_FRAMEWORK_DEFAULT ON)
else()
    set(_EOS_FRAMEWORK_DEFAULT OFF)
endif()
option(EOS_FRAMEWORK "编入业务框架层（framework/）" ${_EOS_FRAMEWORK_DEFAULT})
if(EOS_APP_DEMO AND NOT EOS_FRAMEWORK)
    message(FATAL_ERROR "EOS_APP_DEMO=ON 需要 EOS_FRAMEWORK=ON（demo 的 app.demo 走业务框架层，V8-7）")
endif()

string(REPLACE "," ";" EOS_HDF_CLASS_LIST  "${EOS_HDF_CLASSES}")

foreach(_num_opt EOS_LOG_RING_DEPTH EOS_KV_MAX_ENTRIES)
    if(${_num_opt} AND NOT "${${_num_opt}}" MATCHES "^[0-9]+$")
        message(FATAL_ERROR "${_num_opt} 必须是正整数，当前值 '${${_num_opt}}'")
    endif()
endforeach()

# ─────────────────────────── OS_TARGET → 目录映射（唯一一处）───────────────────────────
# 刻意不新增「选哪个 arch」「选哪个 port」的开关：同一件事两种开关必然漂移。
if(OS_TARGET STREQUAL "native")
    set(EOS_RTOS_DIR   ${EOS_KERNEL_DIR}/rtos/posix)
    set(EOS_ARCH_ISA   "posix")
    set(EOS_CTRL_DIR   ${EOS_DRIVER_DIR}/controller/host)
    set(EOS_DRV_OSAL_DEFAULT "posix")
elseif(OS_TARGET STREQUAL "freertos_posix")
    set(EOS_RTOS_DIR   ${EOS_KERNEL_DIR}/rtos/freertos)
    set(EOS_ARCH_ISA   "posix")
    set(EOS_CTRL_DIR   ${EOS_DRIVER_DIR}/controller/host)
    set(EOS_DRV_OSAL_DEFAULT "freertos")
elseif(OS_TARGET STREQUAL "freertos")
    set(EOS_RTOS_DIR   ${EOS_KERNEL_DIR}/rtos/freertos)
    set(EOS_ARCH_ISA   "cortex-m4")
    set(EOS_CTRL_DIR   ${EOS_DRIVER_DIR}/controller/stm32f4)
    set(EOS_DRV_OSAL_DEFAULT "freertos")
elseif(OS_TARGET STREQUAL "zephyr")
    set(EOS_RTOS_DIR   ${EOS_KERNEL_DIR}/rtos/zephyr)
    set(EOS_ARCH_ISA   "cortex-m4")
    set(EOS_CTRL_DIR   ${EOS_DRIVER_DIR}/controller/stm32f4)
    set(EOS_DRV_OSAL_DEFAULT "zephyr")
else()
    message(FATAL_ERROR "未知 OS_TARGET '${OS_TARGET}'（native | freertos | freertos_posix | zephyr）")
endif()

# ─────────── V6-4：ARM 目标全局 -fno-omit-frame-pointer ───────────
# backtrace 的 fp 链是**跨 TU** 的：调用链上任何一个省略帧指针的函数都会让链
# 在第一层断掉（2026-12-05 实测 depth=1）。必须全局开。
# 用 add_compile_options 而不是 toolchain 的 CMAKE_C_FLAGS_INIT：后者只在**首次
# configure** 时生效，复用 build 目录时 CMAKE_C_FLAGS 已缓存旧值、改了不更新。
# 代价（每个非 leaf 函数多 push/pop fp）V0.6 起不卡体积（见立项 2026-12-05 指示）。
if(OS_TARGET STREQUAL "freertos")
    add_compile_options(-fno-omit-frame-pointer)
endif()

if(EOS_DRV_OSAL_BACKEND STREQUAL "auto")
    set(EOS_DRV_OSAL_BACKEND "${EOS_DRV_OSAL_DEFAULT}")
endif()
set(EOS_DRV_OSAL_DIR ${EOS_DRIVER_DIR}/adapter/osal/${EOS_DRV_OSAL_BACKEND})
if(NOT EXISTS ${EOS_DRV_OSAL_DIR})
    message(FATAL_ERROR "驱动侧 OSAL 后端 '${EOS_DRV_OSAL_BACKEND}' 不存在：${EOS_DRV_OSAL_DIR}")
endif()

# 内核子系统的 KAL 实现文件：freertos_posix 用 port/posix 那份薄壳
if(OS_TARGET STREQUAL "freertos_posix")
    set(EOS_KAL_SOURCES ${EOS_RTOS_DIR}/port/posix/kal_port.c)
else()
    file(GLOB EOS_KAL_SOURCES ${EOS_RTOS_DIR}/kal/*.c)
endif()

# ─────────────────────────── 公共编译选项 ───────────────────────────
# 所有目标完全一致，避免"某个 target 才报的警告"
add_library(eos_flags INTERFACE)

target_compile_options(eos_flags INTERFACE
    -Wall
    -Wextra
    -Werror=return-type
    -Werror=implicit-function-declaration
    -Wshadow
    -Wundef
    -ffunction-sections
    -fdata-sections
    $<$<CONFIG:Debug>:-Og -g3>
)

# V0.9 / V9-18：版本单源——仓库根 VERSION（语义化三段），注入 EOS_VERSION_STR。
# 不注入就退回头文件兜底 "0.0.0-dev"（eos_version.h），不会冒充正式版本号。
set(EOS_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION")
if(EXISTS "${EOS_VERSION_FILE}")
    file(STRINGS "${EOS_VERSION_FILE}" EOS_VERSION_STR LIMIT_COUNT 1)
    string(STRIP "${EOS_VERSION_STR}" EOS_VERSION_STR)
else()
    set(EOS_VERSION_STR "0.0.0-dev")
endif()

target_compile_definitions(eos_flags INTERFACE
    OSAL_PRIO_MAX=16
    BOARD_NAME="${BOARD}"
    EOS_VERSION_STR="${EOS_VERSION_STR}"
)

# 内核子系统对外的 include 面（KAL 契约 + 通用支撑 + 扩展）
target_include_directories(eos_flags INTERFACE
    ${EOS_KERNEL_DIR}/kal/include
    ${EOS_KERNEL_DIR}/utils/include
    ${EOS_KERNEL_DIR}/support/security/include
    ${EOS_KERNEL_DIR}/arch/${EOS_ARCH_ISA}/include
)

# ─────────────────────────── L2a 内核子系统 ───────────────────────────
# 部件（各自 bundle.json，subsystem: kernel）：
#   kal / rtos/<os> / arch/<isa> / components / utils / support
# 这一层没有「驱动」概念；它对 driver/ 一无所知（方向只允许 driver → kernel）
file(GLOB EOS_UTILS_SOURCES   ${EOS_KERNEL_DIR}/utils/*.c)
file(GLOB EOS_SUPPORT_SOURCES ${EOS_KERNEL_DIR}/support/security/*.c)
# 注意：这里用变量拼接（${EOS_KERNEL_DIR}/components），不是字面量 "kernel/components"。
# 上一轮把 kernel/ext 改名成 kernel/components 时只替换了字面量，这一处没被覆盖 ——
# 结果是 GLOB 扫到 0 个文件，diag/trace/cpup/backtrace 静默地没进固件，
# 构建仍然"成功"。路径改写之后一定要看 configure 日志里的源文件计数。
# V0.9 三性（V9-6 精简）：内核配套件可按需关闭（默认全开 = V0.8 行为）。
#   EOS_KCOMP_DIAG / _TRACE / _CPUP / _BACKTRACE：OFF 时该目录源文件不编入 eos_kernel。
#   关闭后对应头文件不再暴露（ext_test 随之跳过）；backtrace 关闭时 bringup 的
#   [bt] 自检打印 depth=0（foundation 按 EOS_KCOMP_BACKTRACE 宏条件编译）。
option(EOS_KCOMP_DIAG      "内核配套件 diag（故障现场）" ON)
option(EOS_KCOMP_TRACE     "内核配套件 trace（事件环）" ON)
option(EOS_KCOMP_CPUP      "内核配套件 cpup（CPU 占用）" ON)
option(EOS_KCOMP_BACKTRACE "内核配套件 backtrace（栈回溯）" ON)

set(EOS_KCMP_SOURCES "")
set(EOS_KCMP_INCLUDES "")
foreach(_kcmp diag trace cpup backtrace)
    string(TOUPPER "${_kcmp}" _KCMP_UP)
    if(EOS_KCOMP_${_KCMP_UP})
        file(GLOB_RECURSE _kcmp_srcs ${EOS_KERNEL_DIR}/components/${_kcmp}/*.c)
        list(APPEND EOS_KCMP_SOURCES ${_kcmp_srcs})
        list(APPEND EOS_KCMP_INCLUDES ${EOS_KERNEL_DIR}/components/${_kcmp}/include)
    endif()
endforeach()
list(LENGTH EOS_KCMP_SOURCES _KCMP_N)
message(STATUS "eos_kernel 配套件：DIAG=${EOS_KCOMP_DIAG} TRACE=${EOS_KCOMP_TRACE} CPUP=${EOS_KCOMP_CPUP} BACKTRACE=${EOS_KCOMP_BACKTRACE}（${_KCMP_N} 个源文件）")

if(NOT EOS_KAL_SOURCES)
    message(FATAL_ERROR "未找到 KAL 实现：${EOS_RTOS_DIR}/kal/*.c（OS_TARGET=${OS_TARGET}）")
endif()

add_library(eos_kernel STATIC
    ${EOS_KAL_SOURCES}
    ${EOS_UTILS_SOURCES}
    ${EOS_SUPPORT_SOURCES}
    ${EOS_KCMP_SOURCES})

# W2/V6-4：backtrace 依赖帧指针链。native 侧只给 backtrace.c 单 TU 加（ext_test
# 只断言"不崩不越界"，不断言深度，单 TU 够用）；ARM 侧在文件上方用 add_compile_options
# **全局**加 -fno-omit-frame-pointer —— fp 链跨 TU，只开单 TU 会在第一层调用者处断，
# 抓不到 V6-4 要求的 ≥3 层。
if(EOS_KCOMP_BACKTRACE)
    set_source_files_properties(
        ${EOS_KERNEL_DIR}/components/backtrace/backtrace.c
        PROPERTIES COMPILE_OPTIONS "-fno-omit-frame-pointer")
endif()

target_link_libraries(eos_kernel PUBLIC eos_flags)
target_include_directories(eos_kernel PUBLIC ${EOS_KCMP_INCLUDES})
# 配套件开关以宏形式传给依赖方（bringup 的 [bt] 自检按 EOS_KCOMP_BACKTRACE 守卫）
foreach(_kcmp DIAG TRACE CPUP BACKTRACE)
    if(EOS_KCOMP_${_kcmp})
        target_compile_definitions(eos_kernel PUBLIC EOS_KCOMP_${_kcmp}=1)
    else()
        target_compile_definitions(eos_kernel PUBLIC EOS_KCOMP_${_kcmp}=0)
    endif()
endforeach()

# native 端口基于 pthread：必须显式链接线程库（Linux 上还需 -pthread 语义）
if(OS_TARGET STREQUAL "native")
    find_package(Threads REQUIRED)
    target_link_libraries(eos_kernel PUBLIC Threads::Threads)
endif()

list(LENGTH EOS_KAL_SOURCES _KAL_N)
list(LENGTH EOS_KCMP_SOURCES _KCMP_N)
message(STATUS "eos_kernel: rtos=${OS_TARGET} arch=${EOS_ARCH_ISA} kal=${_KAL_N} 内核件=${_KCMP_N} 个源文件")

# ─────────────────────────── L2b 驱动子系统 ───────────────────────────
# 七个部件（各自 bundle.json，subsystem: driver）：
#   framework / hdi / adapter / controller_stm32f4 / controller_host / peripheral / pal
# 依赖方向：controller → pal；peripheral → hdi+framework；framework → hdi；
#           framework/adapter → drv_osal（本层唯一 OS 入口）
file(GLOB_RECURSE EOS_FW_SOURCES ${EOS_DRIVER_DIR}/framework/core/*.c)
file(GLOB EOS_FW_UTIL_SOURCES    ${EOS_DRIVER_DIR}/framework/utils/*.c)

file(GLOB EOS_ADP_PLATFORM_SOURCES ${EOS_DRIVER_DIR}/adapter/platform/*.c)
# 后端实现：kal 后端是纯转发，做成头文件内联（见 adapter/osal/kal/README.md），
# 不为 8 个包装函数单独编一个 TU —— 那会稳定增加约 200 B 固件，而它没有任何逻辑。
set(EOS_ADP_OSAL_SOURCES ${EOS_DRIVER_DIR}/adapter/osal/delay.c
                         ${EOS_DRIVER_DIR}/adapter/osal/irq.c)
if(EOS_DRV_OSAL_BACKEND STREQUAL "kal")
    set(EOS_DRV_OSAL_KAL_INLINE 1)
    message(STATUS "eos_driver: 驱动侧 OSAL 后端 = kal（头文件内联，不编 TU）")
else()
    list(APPEND EOS_ADP_OSAL_SOURCES ${EOS_DRV_OSAL_DIR}/drv_osal_${EOS_DRV_OSAL_BACKEND}.c)
endif()

file(GLOB EOS_CTRL_SOURCES ${EOS_CTRL_DIR}/*.c)
file(GLOB_RECURSE EOS_PERIPH_SOURCES ${EOS_DRIVER_DIR}/peripheral/*.c)

# V0.2：统一 mock 层只对 host 目标编译（测试支撑，不进固件）
if(OS_TARGET STREQUAL "native" OR OS_TARGET STREQUAL "freertos_posix")
    file(GLOB EOS_MOCK_SOURCES ${EOS_DRIVER_DIR}/adapter/platform/mock/*.c)
else()
    set(EOS_MOCK_SOURCES "")
endif()

# V0.6（D-V6-06）：host_flash 已从 peripheral/storage 迁到 controller/host/host_flash_ll.c。
# controller/host 只被 native / freertos_posix 收进 EOS_CTRL_DIR（上板目标用 controller/stm32f4），
# 因此 host 版 flash LL 天然不进上板固件，不再需要显式 EXCLUDE。

# 按类裁剪外设：只砍「某一类外设」，核心（注册表/device_tree/hdf_bus）恒留
if(EOS_HDF_CLASS_LIST)
    set(_EOS_HDF_CLASSES_KNOWN gpio uart spi i2c pwm adc)
    foreach(_c ${EOS_HDF_CLASS_LIST})
        if(NOT "${_c}" IN_LIST _EOS_HDF_CLASSES_KNOWN)
            message(FATAL_ERROR
                "EOS_HDF_CLASSES 里有未知外设类 '${_c}'（可选：gpio,uart,spi,i2c,pwm,adc）")
        endif()
    endforeach()
    foreach(_c ${_EOS_HDF_CLASSES_KNOWN})
        if(NOT "${_c}" IN_LIST EOS_HDF_CLASS_LIST)
            list(FILTER EOS_ADP_PLATFORM_SOURCES EXCLUDE REGEX "/${_c}_core\\.c$")
            list(FILTER EOS_CTRL_SOURCES         EXCLUDE REGEX "/${_c}_ll\\.c$")
        endif()
    endforeach()
endif()

set(EOS_DRIVER_SOURCES
    ${EOS_FW_SOURCES} ${EOS_FW_UTIL_SOURCES}
    ${EOS_ADP_PLATFORM_SOURCES} ${EOS_ADP_OSAL_SOURCES}
    ${EOS_CTRL_SOURCES} ${EOS_PERIPH_SOURCES} ${EOS_MOCK_SOURCES})

add_library(eos_driver STATIC ${EOS_DRIVER_SOURCES})
# 注意 framework/core 只给 PRIVATE：hdf_internal.h 是内部头，不能随 PUBLIC 传播给
# foundation/components。以前它随 include 目录外泄，check_deps 按路径拦不住
# （include 写的是 "hdf_internal.h"，看不出路径）—— 收紧成链接期错误更可靠。
# tests 需要它时在 tests/CMakeLists 里逐个显式加目录。
target_include_directories(eos_driver
    PUBLIC
        ${EOS_DRIVER_DIR}/framework/include
        ${EOS_DRIVER_DIR}/hdi/include
        ${EOS_DRIVER_DIR}/pal/include
        ${EOS_DRIVER_DIR}/adapter/osal/include
    PRIVATE
        ${EOS_DRIVER_DIR}/framework/core)
target_link_libraries(eos_driver PUBLIC eos_kernel eos_flags)
if(EOS_DRV_OSAL_KAL_INLINE)
    # PUBLIC：框架/适配/控制器都要看到内联定义（drv_osal.h 的 KAL 段）
    target_compile_definitions(eos_driver PUBLIC DRV_OSAL_BACKEND_KAL=1)
endif()

list(LENGTH EOS_DRIVER_SOURCES _DRV_N)
message(STATUS "eos_driver: ${_DRV_N} 个源文件（framework + adapter + ${EOS_CTRL_DIR} + peripheral + osal=${EOS_DRV_OSAL_BACKEND}）")

# ─────────────────────────── L3 Foundation ───────────────────────────
# 源文件集合由子系统清单决定，不再 GLOB 全收：
#   foundation/subsystems/*.json（唯一真值）→ resolve_subsystems.py 展开源文件
#   → 生成的 subsystems.cmake 被 include。
# 为什么必须这样：GLOB 全收时"裁掉一个子系统"只能靠"编了但没人调用"来自我安慰，
# 删掉目录里的文件反而会因为别的文件引用它而链接失败 —— 那不是裁剪，是碰运气。
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(EOS_GEN_DIR ${CMAKE_BINARY_DIR}/gen)

# 选配载体绝对路径（V0.9：子系统集 + 成员级选择从 project.yaml 读；旧 components-*.yaml
# 没有 subsystems 字段时解析器回退到 --enable）。统一在本处算好，后面组件解析复用。
set(_EOS_CFG_FILE "${EOS_COMPONENTS_FILE}")
if(NOT IS_ABSOLUTE "${_EOS_CFG_FILE}")
    set(_EOS_CFG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/${_EOS_CFG_FILE}")
endif()

execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/resolve_subsystems.py
            --enable "${EOS_SUBSYSTEMS}"
            --config "${_EOS_CFG_FILE}"
            --cmake ${EOS_GEN_DIR}/subsystems.cmake
    RESULT_VARIABLE SUBSYS_RC
    OUTPUT_VARIABLE SUBSYS_OUT
    ERROR_VARIABLE  SUBSYS_ERR)
string(STRIP "${SUBSYS_OUT}" SUBSYS_OUT)
string(STRIP "${SUBSYS_ERR}" SUBSYS_ERR)
if(NOT SUBSYS_RC EQUAL 0)
    message(FATAL_ERROR "子系统集解析失败（EOS_SUBSYSTEMS=${EOS_SUBSYSTEMS}）：\n"
                        "${SUBSYS_OUT}\n${SUBSYS_ERR}")
endif()
include(${EOS_GEN_DIR}/subsystems.cmake)
if(SUBSYS_OUT)
    message(STATUS "${SUBSYS_OUT}")
endif()

if(EOS_FND_SOURCES)
    add_library(eos_fnd STATIC ${EOS_FND_SOURCES})
    target_include_directories(eos_fnd PUBLIC ${EOS_FND_DIR}/include)
    # PUBLIC：svc_reg.c 在库内，app_main 可能在库外用 —— 同一份开关必须两边都可见
    target_compile_definitions(eos_fnd PUBLIC ${EOS_SUB_DEFS} ${EOS_MEMBER_DEFS})
    target_link_libraries(eos_fnd PUBLIC eos_driver eos_flags)
else()
    message(STATUS "eos_fnd: 未实现（S1 起填充）")
endif()

# ─────────────────────────── L4.5 业务框架层（V0.8）───────────────────────────
# 不是子系统/不注册 SA；只依赖 foundation 公共头 + KAL 公共契约。
# EOS_FRAMEWORK 跟随 apps；关闭时整个 framework/ 不编（min 档默认关）。
if(EOS_FRAMEWORK AND TARGET eos_fnd AND EOS_SUBSYS_RUNTIME AND EOS_SUBSYS_HARDWARE)
    file(GLOB EOS_FRAMEWORK_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/framework/src/*.c)
    add_library(eos_framework STATIC ${EOS_FRAMEWORK_SOURCES})
    target_include_directories(eos_framework PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/framework/include)
    target_compile_definitions(eos_framework PUBLIC EOS_FRAMEWORK=1)
    target_link_libraries(eos_framework PUBLIC eos_fnd eos_flags)
    message(STATUS "eos_framework: 业务框架层（${EOS_FRAMEWORK_SOURCES}）")
elseif(EOS_FRAMEWORK)
    message(STATUS "eos_framework: 关闭（需要 eos_fnd + runtime + hardware 集）")
else()
    message(STATUS "eos_framework: 关闭（EOS_FRAMEWORK=OFF）")
endif()

# ─────────────────────────── L4 组件 ───────────────────────────
# 三步固定顺序（V0.4 W2 D-V4-1）：
#   ① 选配清单 ② resolve_components.py 算闭包并展开 sources ③ include 生成的 components.cmake
# 于是“校验通过的闭包”与“实际编进库的 .c”是同一份数据。
# 例外只有一个：net 的适配层必须和 lwIP 编进同一个库（双向符号依赖）。

set(EOS_COMPONENTS_FILE_ABS "${_EOS_CFG_FILE}")
if(NOT EXISTS "${EOS_COMPONENTS_FILE_ABS}")
    message(FATAL_ERROR "选配清单不存在：${EOS_COMPONENTS_FILE_ABS}"
                        "（用 -DEOS_COMPONENTS_FILE=config/xxx.yaml 指定）")
endif()

set(EOS_GEN_DIR ${CMAKE_BINARY_DIR}/gen)
execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/resolve_components.py
            --config "${EOS_COMPONENTS_FILE_ABS}"
            --target "${OS_TARGET}" --board "${BOARD}"
            --allow-missing-services        # 板上无该器件时只告警：kv/fs/ota 在 stm32 上属“编但不跑”
            --emit ${EOS_GEN_DIR}
            --cmake ${EOS_GEN_DIR}/components.cmake
    RESULT_VARIABLE RESOLVE_RC
    OUTPUT_VARIABLE RESOLVE_OUT
    ERROR_VARIABLE  RESOLVE_ERR)
string(STRIP "${RESOLVE_OUT}" RESOLVE_OUT)
string(STRIP "${RESOLVE_ERR}" RESOLVE_ERR)
if(NOT RESOLVE_RC EQUAL 0)
    message(FATAL_ERROR "组件选配失败（清单 ${EOS_COMPONENTS_FILE}）：\n${RESOLVE_OUT}\n${RESOLVE_ERR}")
endif()
if(RESOLVE_OUT)
    message(STATUS "${RESOLVE_OUT}")
endif()
if(RESOLVE_ERR)
    message(STATUS "${RESOLVE_ERR}")      # 里面是 ⚠ 降级告警，不能吞
endif()

# 清单/声明/脚本一变就重新 configure
file(GLOB _EOS_BUNDLES ${EOS_COMP_DIR}/*/*/bundle.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${EOS_COMPONENTS_FILE_ABS}"
    ${_EOS_BUNDLES}
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/resolve_components.py)

include(${EOS_GEN_DIR}/components.cmake)

# ── 第三方：lwIP（vendor 方式，见 third_party/lwip/README.md）──
set(LWIP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lwip)

if("net" IN_LIST EOS_RESOLVED_COMPONENTS)
    set(EOS_NET_ENABLED TRUE)
else()
    set(EOS_NET_ENABLED FALSE)
endif()

if(EOS_NET_ENABLED AND EXISTS ${LWIP_DIR}/src/core/init.c)
    file(GLOB_RECURSE LWIP_SOURCES
         ${LWIP_DIR}/src/core/*.c
         ${LWIP_DIR}/src/api/*.c
         ${LWIP_DIR}/src/netif/*.c)

    # lwIP 2.2 的 netif 下有些文件是无条件编译的（slipif 要 sio_*、zepif/lowpan6/bridgeif
    # 要各自协议支持）。本工程一个都不用，直接排除，否则链接期一堆 undefined reference。
    list(FILTER LWIP_SOURCES EXCLUDE REGEX "/netif/(slipif|zepif|lowpan6|lowpan6_ble|lowpan6_common|bridgeif|bridgeif_fdb)\\.c$")

    # 适配层（sys_arch.c / net_lwip.c）与协议栈编进**同一个库**：分开编会形成双向依赖
    add_library(eos_lwip STATIC ${LWIP_SOURCES} ${EOS_COMP_NET_SOURCES})
    target_include_directories(eos_lwip PUBLIC
        ${LWIP_DIR}/src/include
        ${EOS_COMP_NET_INCLUDE_DIRS})
    set_source_files_properties(${LWIP_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
    target_link_libraries(eos_lwip PUBLIC eos_flags eos_fnd eos_kernel)

    if(EOS_LWIP_POOL STREQUAL "small")
        target_compile_definitions(eos_lwip PUBLIC
            MEM_SIZE=2048
            PBUF_POOL_SIZE=2
            TCP_WND=1072
            TCP_SND_BUF=1072
            MEMP_NUM_TCP_SEG=8)
        message(STATUS "eos_lwip: 池档 small（MEM_SIZE=2048 / PBUF=2 / TCP_WND=1072）")
    endif()

    list(LENGTH LWIP_SOURCES LWIP_N)
    message(STATUS "eos_lwip: ${LWIP_N} 个源文件 + net 适配层（vendor 2.2.0）")
elseif(NOT EOS_NET_ENABLED)
    message(STATUS "eos_lwip: 未选组件 net —— 协议栈与适配层均不参与构建（档 2）")
else()
    message(STATUS "eos_lwip: 未引入（third_party/lwip 不存在）")
endif()

set(COMP_SOURCES ${EOS_COMP_SOURCES})

if(COMP_SOURCES)
    add_library(eos_components STATIC ${COMP_SOURCES})
    target_include_directories(eos_components PUBLIC ${EOS_COMP_INCLUDE_DIRS})
    if(EOS_LOG_RING_DEPTH)
        target_compile_definitions(eos_components PUBLIC LOG_RING_DEPTH=${EOS_LOG_RING_DEPTH}u)
    endif()
    if(EOS_KV_MAX_ENTRIES)
        target_compile_definitions(eos_components PUBLIC KV_MAX_ENTRIES=${EOS_KV_MAX_ENTRIES}u)
    endif()
    target_link_libraries(eos_components PUBLIC eos_fnd eos_flags eos_driver)
    if(TARGET eos_lwip)
        target_link_libraries(eos_components PUBLIC eos_lwip)
    endif()
    list(LENGTH COMP_SOURCES COMP_N)
    message(STATUS "eos_components: ${COMP_N} 个源文件（按选配闭包收集，闭包 = ${EOS_RESOLVED_COMPONENTS}）")
else()
    message(STATUS "eos_components: 空选配（清单里没有任何组件）")
endif()

# ─────────────────────────── 板级（board.yaml → C）───────────────────────────
set(BOARD_GEN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/board/gen)
execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_board.py
            --board ${BOARD} --out ${BOARD_GEN_DIR}
    RESULT_VARIABLE GB_RC
    OUTPUT_VARIABLE GB_OUT
    ERROR_VARIABLE  GB_ERR)
if(NOT GB_RC EQUAL 0)
    message(FATAL_ERROR "gen_board 失败（board=${BOARD}）：\n${GB_ERR}")
endif()
string(STRIP "${GB_OUT}" GB_OUT)
message(STATUS "${GB_OUT}")

if(EXISTS ${BOARD_GEN_DIR}/board_devices.c AND TARGET eos_driver)
    add_library(eos_board STATIC ${BOARD_GEN_DIR}/board_devices.c)
    target_include_directories(eos_board PUBLIC ${BOARD_GEN_DIR})
    target_link_libraries(eos_board PUBLIC eos_driver)
else()
    message(WARNING "board/gen/board_devices.c 未生成：eos_app 将不可用")
endif()

# ─────────────────────────── 目标特定链接 ───────────────────────────
if(OS_TARGET STREQUAL "native")
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/native.cmake)
        include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/native.cmake)
    endif()
elseif(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/${OS_TARGET}.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/${OS_TARGET}.cmake)
else()
    message(WARNING "cmake/${OS_TARGET}.cmake 不存在：OS_TARGET=${OS_TARGET} 尚未接入（S2 起）")
endif()

# ─────────────────────────── 测试 ───────────────────────────
enable_testing()

# ─────────────────────────── L5 应用（demo）───────────────────────────
# 可关：裁剪档里组件/子系统被裁掉时，demo 会引用不存在的符号（log/sensor/…），
# 那是"用例依赖了已裁能力"，不是代码坏了 —— 用一个显式开关把它关掉，
# 而不是让链接错误去解释这件事。
if(EOS_APP_DEMO)
    file(GLOB APP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/apps/demo/*.c)
else()
    set(APP_SOURCES "")
    # 裁剪档的入口（apps/min）**只在 freertos 端口生效**，见 cmake/freertos.cmake。
    # native 侧关掉 demo 就不出 eos_app —— native 不量体积，也不需要"[boot] 日志
    # 跑通"这件事（那条由 ARM 侧的 S3c 与 boot 检查负责）。
    # 两端行为不同是**有意的**，不是漏做。
    message(STATUS "eos_app: 关闭（EOS_APP_DEMO=OFF；native 侧无替代入口）")
endif()

if(OS_TARGET STREQUAL "native" AND APP_SOURCES AND TARGET eos_board AND TARGET eos_fnd)
    add_executable(eos_app ${APP_SOURCES})
    # V0.9 D-7：apps/demo/demo_components.c 读生成的 CONFIG_COMP_*（build/<preset>/gen）
    target_include_directories(eos_app PRIVATE ${CMAKE_BINARY_DIR}/gen)
    if(TARGET eos_components)
        target_link_libraries(eos_app PRIVATE eos_board eos_components eos_fnd)
    else()
        target_link_libraries(eos_app PRIVATE eos_board eos_fnd)
    endif()
    if(TARGET eos_framework)
        target_link_libraries(eos_app PRIVATE eos_framework)
    endif()

    # 冒烟：跑 6 个心跳周期，必须真的收到心跳事件
    add_test(NAME eos_app COMMAND eos_app --ticks 6)
    set_tests_properties(eos_app PROPERTIES
        PASS_REGULAR_EXPRESSION "demo done: ticks=6 heartbeats=[1-9].* led_toggles=[1-9]")
    message(STATUS "eos_app: demo（native）")
elseif(OS_TARGET STREQUAL "native")
    message(STATUS "eos_app: 跳过（需要 board/gen 与 foundation）")
endif()

if(OS_TARGET STREQUAL "native" OR OS_TARGET STREQUAL "freertos_posix")
    add_subdirectory(tests)
else()
    message(STATUS "tests: 跳过（上板运行测试需要串口回传结果，S2c 补）")
endif()

# ─────────────────────────── 汇总 ───────────────────────────
message(STATUS "─────────────────────────────")
message(STATUS " ocean_eos  OS_TARGET = ${OS_TARGET}")
message(STATUS "            BOARD     = ${BOARD}")
message(STATUS "            arch      = ${EOS_ARCH_ISA}")
message(STATUS "            drv_osal  = ${EOS_DRV_OSAL_BACKEND}")
message(STATUS "            build     = ${CMAKE_BINARY_DIR}")
message(STATUS "            选配清单  = ${EOS_COMPONENTS_FILE}")
message(STATUS "            闭包      = ${EOS_RESOLVED_COMPONENTS}")
if(EOS_HDF_CLASS_LIST)
    message(STATUS "            外设类    = ${EOS_HDF_CLASSES}（已裁剪）")
endif()
if(NOT EOS_LWIP_POOL STREQUAL "full")
    message(STATUS "            lwIP 池   = ${EOS_LWIP_POOL}")
endif()
message(STATUS "─────────────────────────────")
