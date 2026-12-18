# arm-none-eabi.cmake —— 交叉编译工具链（Cortex-M4F）
#
# 需要 arm-none-eabi-gcc >= 10.3（Ubuntu 22.04 apt 版本够用）。
# S2b 起产出 ELF：链接脚本与启动文件在 board/mcu/stm32f4/。

set(CMAKE_SYSTEM_NAME      Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(CMAKE_C_COMPILER   arm-none-eabi-gcc)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_SIZE         arm-none-eabi-size)
set(CMAKE_OBJCOPY      arm-none-eabi-objcopy)

# 交叉编译不做 try_run（没有目标机可执行）
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(EOS_MCU_FLAGS "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")

set(CMAKE_C_FLAGS_INIT   "${EOS_MCU_FLAGS} -std=gnu11 -fno-common")
set(CMAKE_ASM_FLAGS_INIT "${EOS_MCU_FLAGS} -x assembler-with-cpp")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
