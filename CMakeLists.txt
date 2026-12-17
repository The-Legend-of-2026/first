cmake_minimum_required(VERSION 3.16)
project(colorrec CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(colorrec
    src/main.cpp
    src/analyze.cpp
    src/camera.cpp
    src/palette.cpp
    src/wic_io.cpp
    src/picker.cpp
    src/body.cpp
)

target_compile_options(colorrec PRIVATE -Wall -Wextra)

# 全部是 Windows 系统自带的库，不需要任何第三方依赖
target_link_libraries(colorrec PRIVATE
    ole32 mf mfplat mfreadwrite mfuuid windowscodecs uuid shell32 gdi32 user32
)

if (MINGW)
    target_link_options(colorrec PRIVATE -static)
endif()

# 把颜色字典拷到可执行文件旁边，程序会自动找 ../data 或 ./data
add_custom_command(TARGET colorrec POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/data ${CMAKE_BINARY_DIR}/data
)
