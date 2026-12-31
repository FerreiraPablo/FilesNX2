cmake_minimum_required(VERSION 3.20)
project(FileExplorerPremium VERSION 1.3.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/source/*.cpp)
add_executable(FileExplorerPremium ${SOURCES})

target_include_directories(FileExplorerPremium PRIVATE
    ${CMAKE_SOURCE_DIR}/source
    ${CMAKE_SOURCE_DIR}/source/app
    ${CMAKE_SOURCE_DIR}/source/core
    ${CMAKE_SOURCE_DIR}/source/platform
    ${CMAKE_SOURCE_DIR}/source/platform/connections
    ${CMAKE_SOURCE_DIR}/source/render
    ${CMAKE_SOURCE_DIR}/source/ui
    ${CMAKE_SOURCE_DIR}/source/ui/browser
    ${CMAKE_SOURCE_DIR}/source/ui/input
    ${CMAKE_SOURCE_DIR}/source/ui/sheets
    ${CMAKE_SOURCE_DIR}/source/ui/viewers
    ${CMAKE_SOURCE_DIR}/source/media
    ${CMAKE_SOURCE_DIR}/source/formats
    ${CMAKE_SOURCE_DIR}/third_party
    ${DEVKITPRO}/portlibs/switch/include
    ${DEVKITPRO}/portlibs/switch/include/SDL2
)

target_compile_options(FileExplorerPremium PRIVATE -Wall -O2 -ffunction-sections -fdata-sections)

# This CMake build is always the native S2 target; the legacy Makefile
# (S1/libnx) build leaves FEP_S2 undefined so S2-only code stays out there.
target_compile_definitions(FileExplorerPremium PRIVATE FEP_S2 FEP_VERSION="${PROJECT_VERSION}")

# SDL2/freetype come from the S1 portlibs (fallback in the S2
# toolchain); EGL/glapi from the S2 portlibs (OunceVK). libounce
# itself (-lnx) is added by the platform toolchain.
target_link_libraries(FileExplorerPremium PRIVATE
    SDL2 SDL2main SDL2_ttf SDL2_image
    freetype harfbuzz bz2 png jpeg webp minizip z
    mpg123 vorbisfile vorbis ogg FLAC
    mbedtls mbedx509 mbedcrypto
    EGL glapi drm_nouveau
    m
)

nx_generate_nacp(FileExplorerPremium.nacp
    NAME "Files"
    AUTHOR "FerreiraPablo"
    VERSION "${PROJECT_VERSION}"
)

nx_create_nro(FileExplorerPremium
    NACP "${CMAKE_CURRENT_BINARY_DIR}/FileExplorerPremium.nacp"
    ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.jpg"
    ROMFS "${CMAKE_CURRENT_SOURCE_DIR}/romfs"
)
