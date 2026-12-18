# freertos_posix.cmake —— 真实 FreeRTOS 内核跑在 Linux 主机上（V0.1 T1）
#
# 目的：验证 B3 的另一半。跑的是**同一份内核 + 同一份 osal_port.c**，
#       只把 Cortex-M 的 port 换成 FreeRTOS 自带的 POSIX 端口（V0.5 起 port 在 rtos/freertos/port/posix）。
#
# 与 freertos.cmake 的差别（只在这三处）：
#   1. port 源码：portable/GCC/ARM_CM4F → portable/ThirdParty/GCC/Posix
#   2. 配置头：rtos/freertos/FreeRTOSConfig.h → rtos/freertos/port/posix/FreeRTOSConfig.h
#   3. 不出 ELF：没有启动文件、没有链接脚本，直接是可执行文件
# 内核源码列表完全相同——这正是"同一份代码跑两个 OS"的证据所在。
#
# 上游源码一个字节都不改（验收项 A5）。

set(FREERTOS_TP ${CMAKE_SOURCE_DIR}/third_party/freertos/FreeRTOS-Kernel)
set(EOS_POSIX_PORT_DIR ${FREERTOS_TP}/portable/ThirdParty/GCC/Posix)

if(NOT EXISTS ${FREERTOS_TP}/tasks.c)
    message(FATAL_ERROR "缺 FreeRTOS 源码：${FREERTOS_TP}/tasks.c\n"
                        "先跑：git submodule update --init ocean-eos/third_party/freertos/FreeRTOS-Kernel")
endif()

if(NOT EXISTS ${EOS_POSIX_PORT_DIR}/port.c)
    message(FATAL_ERROR "缺 POSIX 端口：${EOS_POSIX_PORT_DIR}/port.c\n"
                        "V11.3.0 应位于 portable/ThirdParty/GCC/Posix；版本不符则走 §4.1 方案 B（QEMU）")
endif()

find_package(Threads REQUIRED)

# ─────────────────────────── 内核 ───────────────────────────
# 前五项与 freertos.cmake 一字不差：这是"同一份内核"的可核对证据。
set(FREERTOS_SOURCES
    ${FREERTOS_TP}/tasks.c
    ${FREERTOS_TP}/queue.c
    ${FREERTOS_TP}/list.c
    ${FREERTOS_TP}/timers.c
    ${FREERTOS_TP}/event_groups.c
    # ↓ 唯一差异：port 层换 POSIX
    ${EOS_POSIX_PORT_DIR}/port.c
    ${EOS_POSIX_PORT_DIR}/utils/wait_for_event.c
)

add_library(freertos_kernel STATIC ${FREERTOS_SOURCES})

# 上游 port.c 里有 `#if __APPLE__`，配合我们的 -Wundef 会刷一条警告。
# 不是我们的代码，也不改它（A5），按文件单独关掉这条。
set_source_files_properties(${EOS_POSIX_PORT_DIR}/port.c PROPERTIES
    COMPILE_OPTIONS "-Wno-undef")

target_include_directories(freertos_kernel PUBLIC
    ${FREERTOS_TP}/include
    ${EOS_POSIX_PORT_DIR}
    ${EOS_POSIX_PORT_DIR}/utils
    ${CMAKE_SOURCE_DIR}/kernel/rtos/freertos/port/posix
)

# pthread：POSIX 端口的任务就是 pthread，信号用 SIGUSR1/SIGALRM
target_link_libraries(freertos_kernel PUBLIC eos_flags Threads::Threads)

if(TARGET eos_kernel)
    target_link_libraries(eos_kernel PUBLIC freertos_kernel)
endif()

message(STATUS "freertos_kernel: V11.3.x @ POSIX port（host 可执行，非 ARM）")

# ─────────────────────────── 不出 ELF ───────────────────────────
# 没有 startup_stm32f407.s、没有 stm32f407.ld：这里是 host 可执行文件，
# 由 CMake 默认链接规则产出，因此本文件不定义 eos_app。
# 应用侧（apps/demo）在 T1 不接入——T1 只回答"端口一致性 10 项能不能绿"。
