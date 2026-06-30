# CMake 最低版本要求（必须写在第一行）
cmake_minimum_required(VERSION 3.5)

# 引入龙芯交叉编译工具链（必须放在 project 前面）
include(cross.cmake)

# 定义项目名称（随便起，不影响运行）
project(loongson_2k0300_gpio)

# 使用 C++11 标准（稳定、兼容龙芯）
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ===================== OpenCV 配置 =====================
# 指定你本地编译好的 OpenCV 路径
set(OpenCV_DIR /home/hutao/桌面/opencv-4.x/install/lib/cmake/opencv4)

# 自动查找 OpenCV 头文件 + 库文件
find_package(OpenCV REQUIRED)
# =======================================================

# 告诉编译器：头文件放在 lib 文件夹里
include_directories(lib)

# 自动搜索 src 文件夹下所有 .c 和 .cpp 源代码
file(GLOB_RECURSE SRC_FILES
    src/*.cpp
    src/*.c
)

# 生成可执行文件
add_executable(run
    main.c
    ${SRC_FILES}
)

# 查找系统线程库
find_package(Threads REQUIRED)

# 链接线程库 + OpenCV
target_link_libraries(run PRIVATE Threads::Threads ${OpenCV_LIBS})