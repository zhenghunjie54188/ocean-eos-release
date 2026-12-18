# Zephyr 应用壳：把 kernel 子系统（kal+rtos/zephyr+utils+support）编进 native_sim，跑同一份一致性用例
#
# 为什么单独一个 CMake 工程而不是塞进主 CMakeLists：
#   主构建是"宿主无关的静态库集合"，Zephyr 要求由它接管整个 link 流程
#   （find_package(Zephyr) 会注入 toolchain、链接脚本、Kconfig 生成）。
#   两者混在一个 CMakeLists 里会互相污染缓存，所以分成独立入口，
#   用 tools/zephyr_build.sh 驱动。
#
# 用法（不需要 west，直接 cmake；ZEPHYR_BASE 指向 Zephyr 源码树）：
#   bash tools/zephyr_build.sh

cmake_minimum_required(VERSION 3.20.0)

# ZEPHYR_BASE 没设时按安装脚本的默认位置兜底
if(NOT DEFINED ENV{ZEPHYR_BASE})
    if(EXISTS "$ENV{HOME}/zephyrproject/zephyr")
        set(ENV{ZEPHYR_BASE} "$ENV{HOME}/zephyrproject/zephyr")
    endif()
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(eos_kernel_zephyr)

set(EOS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

# V0.5：KAL 实现随 RTOS 走（rtos/zephyr/kal/），公共支撑在 utils/ 与 support/security/
target_sources(app PRIVATE
    ${EOS_ROOT}/kernel/utils/err.c
    ${EOS_ROOT}/kernel/utils/version.c
    ${EOS_ROOT}/kernel/utils/dump.c
    ${EOS_ROOT}/kernel/support/security/panic.c
    ${EOS_ROOT}/kernel/support/security/stack_guard.c
    ${EOS_ROOT}/kernel/rtos/zephyr/kal/kal_port.c
    ${EOS_ROOT}/tests/osal_conformance/test_osal.c
    ${CMAKE_CURRENT_SOURCE_DIR}/app_main.c
)

target_include_directories(app PRIVATE
    ${EOS_ROOT}/kernel/kal/include
    ${EOS_ROOT}/kernel/utils/include
    ${EOS_ROOT}/kernel/support/security/include
)

# 用例自带 int main(int argc, char **argv)，而 Zephyr 调用的是 main(void)。
# 直接链进去 argc 会取到寄存器里的残留值 → 起始序号随机 → 整份用例被跳过。
# 改名为 eos_osal_test_main，由 app_main.c 用确定的 argv 包一层。
set_source_files_properties(${EOS_ROOT}/tests/osal_conformance/test_osal.c
    PROPERTIES COMPILE_DEFINITIONS "main=eos_osal_test_main")
