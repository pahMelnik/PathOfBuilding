cmake_minimum_required(VERSION 3.20)
project(pob_macos LANGUAGES C OBJC)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LUAJIT REQUIRED IMPORTED_TARGET luajit)
pkg_check_modules(RAYLIB REQUIRED IMPORTED_TARGET raylib)
pkg_check_modules(WEBP REQUIRED IMPORTED_TARGET libwebp)
pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg>=3)
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)
find_library(APPKIT_FRAMEWORK AppKit REQUIRED)

add_executable(pob runtime.c input.c platform.c images.c render.c font.c
    macos.m subscript.c)
target_compile_features(pob PRIVATE c_std_11)
target_compile_options(pob PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(pob PRIVATE
    POB_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(pob PRIVATE PkgConfig::LUAJIT PkgConfig::RAYLIB
    PkgConfig::WEBP PkgConfig::TURBOJPEG ZLIB::ZLIB Threads::Threads
    ${APPKIT_FRAMEWORK})
