cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# ─────────────────────────────────────────────────────────────
# 版本号管理（格式：主版本号.次版本号.构建序号 = M.m.b）
#   构建序号 b：每次成功构建自动 +1
#     （配置时从 version_build.txt 读入并编进固件，
#       链接成功后 POST_BUILD 把计数 +1；
#       计数文件变化又触发重新配置，形成每次构建递增的闭环）
#   次版本号 m：新增功能时 +1，构建序号归 0
#     （python tools/bump_version.py minor）
#   主版本号 M：整体方案重大变动时，须人工确认后手动递增
#     （python tools/bump_version.py major --major-confirm）
# ─────────────────────────────────────────────────────────────
file(READ "${CMAKE_CURRENT_LIST_DIR}/version_build.txt" VERSION_BUILD_STR)
string(STRIP "${VERSION_BUILD_STR}" VERSION_BUILD_STR)

project(Winsp32_Screen_Controler VERSION 20.0.${VERSION_BUILD_STR})

# version_build.txt 变化时触发 CMake 重新配置
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_LIST_DIR}/version_build.txt")

# 构建成功（重新链接）后构建序号 +1；ninja 无改动时不执行
find_package(Python3 REQUIRED)
add_custom_command(TARGET Winsp32_Screen_Controler.elf POST_BUILD
    COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_LIST_DIR}/tools/bump_build.py"
            "${CMAKE_CURRENT_LIST_DIR}/version_build.txt"
    COMMENT "bump build number"
    VERBATIM)
