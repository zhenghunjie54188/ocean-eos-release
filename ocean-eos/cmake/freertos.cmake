# freertos.cmake —— FreeRTOS 内核 + 板级启动 + 应用链接
#
# S2a：内核编成静态库；S2b：加启动文件、链接脚本，出 ELF。
# 上游源码一个字节都不改（验收项 A5）；所有配置差异都在 kernel/rtos/freertos/FreeRTOSConfig.h
# （V0.5：配置随 RTOS 走 —— 配置头属于「这个 RTOS 的实现」，不属于全局 config/）。

set(FREERTOS_TP   ${CMAKE_SOURCE_DIR}/third_party/freertos/FreeRTOS-Kernel)
set(BOARD_MCU_DIR ${CMAKE_SOURCE_DIR}/board/mcu/stm32f4)

if(NOT EXISTS ${FREERTOS_TP}/tasks.c)
    message(FATAL_ERROR
        "找不到 FreeRTOS 源码：${FREERTOS_TP}/tasks.c\n"
        "请先执行（需要网络）：\n"
        "  git submodule add https://github.com/FreeRTOS/FreeRTOS-Kernel \\\n"
        "      third_party/freertos/FreeRTOS-Kernel\n"
        "  cd third_party/freertos/FreeRTOS-Kernel && git checkout V11.3.0")
endif()

if(NOT EXISTS ${BOARD_MCU_DIR}/stm32f407.ld)
    message(FATAL_ERROR "找不到链接脚本：${BOARD_MCU_DIR}/stm32f407.ld")
endif()

# ─────────────────────────── FreeRTOS 内核 ───────────────────────────
set(FREERTOS_SOURCES
    ${FREERTOS_TP}/tasks.c
    ${FREERTOS_TP}/queue.c
    ${FREERTOS_TP}/list.c
    ${FREERTOS_TP}/timers.c
    ${FREERTOS_TP}/event_groups.c
    ${FREERTOS_TP}/portable/GCC/ARM_CM4F/port.c
)

# 部分版本把中断入口拆到 portasm.c，V11.3.0 没有；有就一并编进来。
if(EXISTS ${FREERTOS_TP}/portable/GCC/ARM_CM4F/portasm.c)
    list(APPEND FREERTOS_SOURCES ${FREERTOS_TP}/portable/GCC/ARM_CM4F/portasm.c)
endif()

add_library(freertos_kernel STATIC ${FREERTOS_SOURCES})

target_include_directories(freertos_kernel PUBLIC
    ${FREERTOS_TP}/include
    ${FREERTOS_TP}/portable/GCC/ARM_CM4F
    ${CMAKE_SOURCE_DIR}/kernel/rtos/freertos
    ${CMAKE_SOURCE_DIR}/board/gen
)
target_link_libraries(freertos_kernel PUBLIC eos_flags)

if(TARGET eos_kernel)
    target_link_libraries(eos_kernel PUBLIC freertos_kernel)
endif()

message(STATUS "freertos_kernel: V11.3.x @ ${FREERTOS_TP}")

# ─────────────────────────── 板级启动 ───────────────────────────
# 必须直接编进可执行文件。放进静态库会被 --gc-sections 丢掉，
# 表现是"链接通过、复位后跑飞"——这是最难查的一类。
set(BOARD_MCU_SOURCES
    ${BOARD_MCU_DIR}/startup_stm32f407.s
    ${BOARD_MCU_DIR}/system_stm32f4.c
    ${BOARD_MCU_DIR}/console.c
    ${BOARD_MCU_DIR}/uart_link.c
)

# 节点间链路（V7-6）。默认关：只有两节点联调脚本会打开它，正常固件不该多占
# 一个任务 + USART2。打开时同时给出本节点号（EOS_DIST_NODE_ID）。
option(EOS_DIST_LINK "启用节点间链路（USART2 + dist_link）" OFF)
set(EOS_DIST_NODE_ID "1" CACHE STRING "本节点号（1..7），EOS_DIST_LINK=ON 时生效")
if(EOS_DIST_LINK)
    list(APPEND BOARD_MCU_SOURCES ${BOARD_MCU_DIR}/dist_node.c)
endif()

# ─────────────────────────── 应用（出 ELF）───────────────────────────
# 必须尊重 EOS_APP_DEMO：CMakeLists.txt 里那个开关的注释写着"裁剪档里 demo 会
# 引用不存在的符号，用一个显式开关把它关掉"。但本文件以前无条件 glob，导致
# 开关只在 native 端口有效 —— ARM 裁掉 runtime 时照样编 demo，
# 链接期 undefined reference 到 fnd_event_* / fnd_timer_*。
# 这个缺陷一直看不见，是因为 subsys_matrix.sh 用 native 跑四档（V7-4 只覆盖 native 一侧）。
# 注意判断顺序：`option(EOS_APP_DEMO ...)` 在 CMakeLists.txt 第 460 行才声明，
# 而本文件在它之前被 include —— 直接写 `if(EOS_APP_DEMO)` 时变量尚未定义，
# 会恒走 else 分支，连全量档都不出 ELF。
# 所以判据写成"显式关了才关"，未定义一律当开。
#
# 关掉 demo 时改编 apps/min：那个入口只依赖 board + foundation，
# 让裁剪档仍能出 ELF（量体积、看启动日志）。没有它的话，裁掉 runtime 的档位
# 连"体积是多少"都答不出来 —— V7-7 在裁剪档上等于没有数据。
if(DEFINED EOS_APP_DEMO AND NOT EOS_APP_DEMO)
    file(GLOB APP_SOURCES ${CMAKE_SOURCE_DIR}/apps/min/*.c)
    message(STATUS "eos_app: 裁剪档入口（apps/min，无组件业务）")
else()
    file(GLOB APP_SOURCES ${CMAKE_SOURCE_DIR}/apps/demo/*.c)
endif()

if(APP_SOURCES AND TARGET eos_board AND TARGET eos_fnd)
    add_executable(eos_app ${APP_SOURCES} ${BOARD_MCU_SOURCES})
    # V0.9 D-7：apps/demo/demo_components.c 读生成的 CONFIG_COMP_*
    target_include_directories(eos_app PRIVATE ${CMAKE_BINARY_DIR}/gen)

    # 节点间链路开关与节点号：只对 eos_app 生效（app_main.c 与 board 源都在这个目标里）。
    # 放在这里而不是全局 add_definitions，是为了让 "开了链路" 这件事在构建日志里
    # 一眼可见 —— 两节点联调时最怕的就是两边其实一个都没开。
    if(EOS_DIST_LINK)
        target_compile_definitions(eos_app PRIVATE
            EOS_DIST_LINK=1
            EOS_DIST_NODE_ID=${EOS_DIST_NODE_ID})
        message(STATUS "eos_app: 节点间链路已启用（node=${EOS_DIST_NODE_ID}, USART2）")
    endif()

    # V6-2 / T14 的 ARM 侧实证：ISR 守卫自检（默认关）。
    # 开了才会：① 编入 tests/exam/isr_guard_selftest.c；
    #           ② FreeRTOSConfig.h 里 configUSE_TICK_HOOK=1（tick hook 在 SysTick ISR 里跑）。
    # 默认关的理由：正常固件不需要每个 tick 走一次额外函数，体积口径也不该被测试代码影响。
    # verify_all 的 S4c 用独立构建目录 build/verify-isr 打开它，跑 QEMU 读 [isr-guard] PASS。
    if(EOS_ISR_GUARD_SELFTEST)
        target_sources(eos_app PRIVATE ${CMAKE_SOURCE_DIR}/tests/exam/isr_guard_selftest.c)
        # 宏必须同时传给 FreeRTOS 内核：tasks.c 里 configUSE_TICK_HOOK=1 时会去调
        # vApplicationTickHook，两边宏不一致就是「内核以为要调、应用没定义」的链接错误。
        # 用 PUBLIC 让它经链接自动传到 eos_app，不必重复声明。
        if(TARGET freertos_kernel)
            target_compile_definitions(freertos_kernel PUBLIC EOS_ISR_GUARD_SELFTEST=1)
        else()
            target_compile_definitions(eos_app PRIVATE EOS_ISR_GUARD_SELFTEST=1)
        endif()
        # 自检文件 include "kal.h" 与 FreeRTOS 两个头，而 app_main 本身不用它们，
        # eos_app 的 include 路径里未必有。显式补上，别指望经 eos_fnd 间接传播。
        target_include_directories(eos_app PRIVATE
            ${CMAKE_SOURCE_DIR}/kernel/kal/include
            ${CMAKE_SOURCE_DIR}/third_party/freertos/FreeRTOS-Kernel/include
            ${CMAKE_SOURCE_DIR}/third_party/freertos/FreeRTOS-Kernel/portable/GCC/ARM_CM4F
            ${CMAKE_SOURCE_DIR}/kernel/rtos/freertos
        )
        message(STATUS "eos_app: ISR 守卫自检已编入（EOS_ISR_GUARD_SELFTEST=1）")
    endif()

    # 显式给 .elf 后缀（V0.3 W1 复核发现的问题）：CMAKE_SYSTEM_NAME=Generic 时
    # CMake 默认不加任何后缀，产物叫 build/freertos/eos_app，而 tools/exam.sh 的 P8、
    # size_budget 的示例、V0.x 交付报告里的命令一直写的是 eos_app.elf。
    # 结果 P8 的 ARM 分支永远找不到文件 → 判 WARN，"量尺不存在"这件事被一句 WARN
    # 掩盖，和 V0.2 把 0 覆盖判 PASS 是同一类错误。名字统一到文档已有的 .elf。
    set_target_properties(eos_app PROPERTIES SUFFIX ".elf")

    # 链接脚本必须显式列为文件依赖。
    # 只写在 target_link_options 里的 -T 只是一条命令行参数，CMake 不知道它是
    # 一个"读了就得跟着变"的输入：改了 .ld 后 ninja 仍然报 "no work to do"，
    # 跑的还是旧 ELF。V0.5 在这里白跑过一轮验收 —— 链接脚本里的 _init 已经修好，
    # 但构建没重链，QEMU 里崩的还是上一版固件，看起来像"修复无效"。
    set_target_properties(eos_app PROPERTIES
        LINK_DEPENDS ${BOARD_MCU_DIR}/stm32f407.ld)
    # eos_components 必须进链接：否则"--gc-sections"会把没人调用的组件整段丢掉，
    # 结果是"组件做完了，但固件里根本没有"，体积数字也就失真。
    if(TARGET eos_components)
        target_link_libraries(eos_app PRIVATE eos_board eos_components eos_fnd freertos_kernel m)
    else()
        target_link_libraries(eos_app PRIVATE eos_board eos_fnd freertos_kernel m)
    endif()
    if(TARGET eos_framework)
        target_link_libraries(eos_app PRIVATE eos_framework)
    endif()

    target_link_options(eos_app PRIVATE
        -T${BOARD_MCU_DIR}/stm32f407.ld
        -Wl,--gc-sections
        -Wl,--print-memory-usage
        -Wl,-Map=${CMAKE_BINARY_DIR}/eos_app.map
        -specs=nano.specs
        -specs=nosys.specs
    )

    # 每次构建顺手报体积，省得手敲 size
    add_custom_command(TARGET eos_app POST_BUILD
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:eos_app>
        COMMENT "size: eos_app")

    message(STATUS "eos_app: freertos ELF（向量表 + 链接脚本 + nano newlib）")
else()
    message(STATUS "eos_app: 跳过（需要 board/gen 与 foundation）")
endif()
