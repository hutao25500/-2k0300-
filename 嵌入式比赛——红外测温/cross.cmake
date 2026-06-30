# 开关：ON = 开启交叉编译（给龙芯用）
option(CROSS_COMPILE "Enable cross-compilation" ON)

# 如果开启交叉编译
if(CROSS_COMPILE)
    # 目标系统：Linux
    set(CMAKE_SYSTEM_NAME Linux)
    # 目标CPU架构：龙芯 LoongArch64
    set(CMAKE_SYSTEM_PROCESSOR loongarch64)
    
    # 龙芯交叉编译器所在路径（你电脑上的路径）
    set(TOOLCHAIN_DIR "/opt/loongson-gnu-toolchain-8.3-x86_64-loongarch64-linux-gnu-rc1.6")
    
    # 指定 C++ 编译器
    set(CMAKE_CXX_COMPILER "${TOOLCHAIN_DIR}/bin/loongarch64-linux-gnu-g++")
    # 指定 C 编译器
    set(CMAKE_C_COMPILER "${TOOLCHAIN_DIR}/bin/loongarch64-linux-gnu-gcc")
    
    # 编译器系统库路径
    set(CMAKE_FIND_ROOT_PATH "${TOOLCHAIN_DIR}/loongarch64-linux-gnu/sysroot" "${TOOLCHAIN_DIR}")
    
    # 交叉编译规则（固定写法，不用改）
    set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
endif()