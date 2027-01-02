# VPMU, the app (src/vpmu-app): the games VPMU runs and their sets, a check of the install with its fixes, and the
# version. Dear ImGui (ext/imgui) on SDL3; the library (vpmu64.dll, libvpmu.so, libvpmu.dylib) is loaded at run
# time from the plugin folder Visual Pinball X loads, so the app is built on its own:
#
#    cmake -S src/vpmu-app -B build-app [-G Ninja -DCMAKE_BUILD_TYPE=Release]
#    cmake --build build-app --config Release
#
# gives build-app/Release/VPMU.exe (Windows), vpmu (Linux) or VPMU.app (macOS). The version is the plugin's
# (src/vpx-plugin/plugin.cfg): the app and the plugin it checks are one release.
#
# Two things are downloaded when the build is configured, each pinned and checked by its SHA-512: SDL3's source
# archive (built here and linked statically) and the font (Noto Sans, SIL Open Font License), which is compiled
# into the app. VPMU_SDL3_URL and VPMU_FONT_URL may name copies of the same files (a path) instead.
#
# Linux needs the X11, Wayland, EGL and OpenGL development headers SDL3 builds its video drivers with (Ubuntu:
# libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev
# libwayland-dev libdecor-0-dev libdbus-1-dev libegl-dev libgl-dev; without libegl-dev SDL3 leaves Wayland out);
# SDL3 opens those libraries at run time, the app links none of them.
cmake_minimum_required(VERSION 3.25)

get_filename_component(VPMU_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
file(STRINGS "${VPMU_ROOT}/src/vpx-plugin/plugin.cfg" _vpmu_cfg_version REGEX "^version *= *\"[0-9.]+\"")
string(REGEX REPLACE "^version *= *\"([0-9.]+)\".*$" "\\1" VPMU_VERSION "${_vpmu_cfg_version}")
if(NOT VPMU_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
   message(FATAL_ERROR "src/vpx-plugin/plugin.cfg names no version")
endif()

set(_vpmu_languages C CXX)
if(APPLE)
   list(APPEND _vpmu_languages OBJCXX)
endif()
project(vpmu_app VERSION ${VPMU_VERSION} LANGUAGES ${_vpmu_languages})

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
   set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
# the C runtime linked in (MSVC), for SDL3 too: VPMU.exe is one file
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# --- SDL3, release-3.4.22, static, only what a window with a renderer needs
include(FetchContent)
set(VPMU_SDL3_URL "https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz"
   CACHE STRING "SDL3's source archive, release-3.4.22 (or a copy of it)")
FetchContent_Declare(SDL3
   URL "${VPMU_SDL3_URL}"
   URL_HASH SHA512=929dc9e8b8ef75eed1a54cb8d9cecdcf6b47e56851ae47323499361cef96d5f1469a4f7109d9fe37fa50c83737972957e974a3309764a07e78dfd973f89ee447
   DOWNLOAD_EXTRACT_TIMESTAMP ON
)
foreach(_off SDL_SHARED SDL_TEST_LIBRARY SDL_TESTS SDL_EXAMPLES SDL_INSTALL SDL_AUDIO SDL_CAMERA SDL_JOYSTICK
             SDL_HAPTIC SDL_HIDAPI SDL_SENSOR SDL_POWER SDL_LIBURING SDL_IBUS SDL_LIBUDEV SDL_OPENVR)
   set(${_off} OFF CACHE BOOL "" FORCE)
endforeach()
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(SDL3)

# --- the font: Noto Sans Regular (Latin, Greek, Cyrillic), from the Noto project's own site repository at the
# commit below; its licence is licenses/NotoSans-OFL.txt
set(VPMU_FONT_URL
   "https://raw.githubusercontent.com/notofonts/notofonts.github.io/28b15b4b43b7bed62b5cf6e6b0b5ff5846270535/fonts/NotoSans/unhinted/ttf/NotoSans-Regular.ttf"
   CACHE STRING "NotoSans-Regular.ttf (or a copy of it)")
set(_vpmu_font "${CMAKE_CURRENT_BINARY_DIR}/NotoSans-Regular.ttf")
set(_vpmu_font_hash SHA512=a931009a0b633462154336c3af852d5518bc2a1aeba950e41c338249a16bcf06198846d248984f2f0bfcd6e067cf3f069e081bb287cd6c52ff87b49a67d934f3)
if(NOT EXISTS "${_vpmu_font}")
   if(EXISTS "${VPMU_FONT_URL}")
      file(COPY_FILE "${VPMU_FONT_URL}" "${_vpmu_font}.part")
   else()
      file(DOWNLOAD "${VPMU_FONT_URL}" "${_vpmu_font}.part" STATUS _vpmu_font_status)
      list(GET _vpmu_font_status 0 _vpmu_font_code)
      if(NOT _vpmu_font_code EQUAL 0)
         file(REMOVE "${_vpmu_font}.part")
         message(FATAL_ERROR "the font could not be downloaded: ${_vpmu_font_status}")
      endif()
   endif()
   file(SHA512 "${_vpmu_font}.part" _vpmu_font_sha)
   if(NOT "SHA512=${_vpmu_font_sha}" STREQUAL "${_vpmu_font_hash}")
      file(REMOVE "${_vpmu_font}.part")
      message(FATAL_ERROR "the font is not the one pinned here (SHA-512 ${_vpmu_font_sha})")
   endif()
   file(RENAME "${_vpmu_font}.part" "${_vpmu_font}")
endif()

# --- what the app shows as it is: the font and the licences of what is compiled in
set(_vpmu_embedded "${CMAKE_CURRENT_BINARY_DIR}/embedded.cpp")
add_custom_command(OUTPUT "${_vpmu_embedded}"
   COMMAND ${CMAKE_COMMAND} -DOUT=${_vpmu_embedded}
      "-DFILES=font_noto_sans=${_vpmu_font}|license_imgui=${VPMU_ROOT}/ext/imgui/LICENSE.txt|license_sdl3=${sdl3_SOURCE_DIR}/LICENSE.txt|license_noto_sans=${CMAKE_CURRENT_SOURCE_DIR}/licenses/NotoSans-OFL.txt|license_zlib=${VPMU_ROOT}/ext/zlib/LICENSE|license_lzma=${CMAKE_CURRENT_SOURCE_DIR}/licenses/LZMA-SDK.txt|license_zstd=${VPMU_ROOT}/ext/zstd/LICENSE"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake"
   DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake" "${_vpmu_font}" "${VPMU_ROOT}/ext/imgui/LICENSE.txt"
      "${sdl3_SOURCE_DIR}/LICENSE.txt" "${CMAKE_CURRENT_SOURCE_DIR}/licenses/NotoSans-OFL.txt"
      "${VPMU_ROOT}/ext/zlib/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/licenses/LZMA-SDK.txt" "${VPMU_ROOT}/ext/zstd/LICENSE"
   VERBATIM)

# --- the ROM builder's decoders: zlib's inflate (Deflate, gzip) with its Deflate64 decoder (contrib/infback9), the
# LZMA SDK's 7z reader (LZMA, LZMA2) and zstd's decoder (Zstandard), all in the repository (ext/zlib, ext/infback9,
# ext/lzma, ext/zstd)
set(_zlib "${VPMU_ROOT}/ext/zlib")
set(_infback9 "${VPMU_ROOT}/ext/infback9")
add_library(vpmu_zlib STATIC
   ${_zlib}/adler32.c ${_zlib}/crc32.c ${_zlib}/inffast.c ${_zlib}/inflate.c ${_zlib}/inftrees.c ${_zlib}/zutil.c
   ${_infback9}/infback9.c ${_infback9}/inftree9.c)
target_include_directories(vpmu_zlib PUBLIC ${_zlib} ${_infback9})
set(_lzma "${VPMU_ROOT}/ext/lzma")
add_library(vpmu_lzma STATIC
   ${_lzma}/7zArcIn.c ${_lzma}/7zBuf.c ${_lzma}/7zCrc.c ${_lzma}/7zCrcOpt.c ${_lzma}/7zDec.c ${_lzma}/7zStream.c
   ${_lzma}/Alloc.c ${_lzma}/Bcj2.c ${_lzma}/Bra.c ${_lzma}/Bra86.c ${_lzma}/BraIA64.c ${_lzma}/CpuArch.c
   ${_lzma}/Delta.c ${_lzma}/Lzma2Dec.c ${_lzma}/LzmaDec.c)
target_include_directories(vpmu_lzma PUBLIC ${_lzma})
set(_zstd "${VPMU_ROOT}/ext/zstd")
add_library(vpmu_zstd STATIC
   ${_zstd}/common/debug.c ${_zstd}/common/entropy_common.c ${_zstd}/common/error_private.c ${_zstd}/common/fse_decompress.c
   ${_zstd}/common/xxhash.c ${_zstd}/common/zstd_common.c ${_zstd}/decompress/huf_decompress.c ${_zstd}/decompress/zstd_ddict.c
   ${_zstd}/decompress/zstd_decompress.c ${_zstd}/decompress/zstd_decompress_block.c)
target_include_directories(vpmu_zstd PUBLIC ${_zstd})
target_compile_definitions(vpmu_zstd PRIVATE ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0)
if(MSVC)
   target_compile_options(vpmu_zlib PRIVATE /W0)
   target_compile_options(vpmu_lzma PRIVATE /W0)
   target_compile_options(vpmu_zstd PRIVATE /W0)
   target_compile_definitions(vpmu_zlib PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
   target_compile_options(vpmu_zlib PRIVATE -w)
   target_compile_options(vpmu_lzma PRIVATE -w)
   target_compile_options(vpmu_zstd PRIVATE -w)
endif()

# --- the devices of the Spike 2 sets VPMU has, which the builder compares a custom's with (rombuild/spike2_tables.h)
set(_vpmu_devices "${CMAKE_CURRENT_BINARY_DIR}/spike2_devices.cpp")
add_custom_command(OUTPUT "${_vpmu_devices}"
   COMMAND ${CMAKE_COMMAND} -DOUT=${_vpmu_devices} "-DFILES=spike2_devices_txt=${CMAKE_CURRENT_SOURCE_DIR}/rombuild/spike2_devices.txt"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake"
   DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake" "${CMAKE_CURRENT_SOURCE_DIR}/rombuild/spike2_devices.txt"
   VERBATIM)
add_library(vpmu_spike2_devices STATIC "${_vpmu_devices}")

# --- Dear ImGui, with the SDL3 backends
set(_imgui "${VPMU_ROOT}/ext/imgui")
add_library(vpmu_imgui STATIC
   ${_imgui}/imgui.cpp ${_imgui}/imgui_draw.cpp ${_imgui}/imgui_tables.cpp ${_imgui}/imgui_widgets.cpp
   ${_imgui}/backends/imgui_impl_sdl3.cpp ${_imgui}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(vpmu_imgui PUBLIC ${_imgui} ${_imgui}/backends)
target_compile_definitions(vpmu_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEMO_WINDOWS)
target_compile_features(vpmu_imgui PUBLIC cxx_std_20)
target_link_libraries(vpmu_imgui PUBLIC SDL3::SDL3-static)

# --- the app
set(_vpmu_sources
   main.cpp app.h ui.cpp common.cpp common.h platform.h ini.cpp ini.h sha256.cpp sha256.h vpx.cpp vpx.h
   library.cpp library.h customs.cpp customs.h looks.h checks.cpp checks.h update.cpp update.h "${_vpmu_embedded}"
   rombuild/builder.h rombuild/internal.h rombuild/engine.cpp rombuild/machines.cpp rombuild/sets.h rombuild/sets.cpp
   rombuild/sets_data.cpp rombuild/source.h rombuild/source.cpp rombuild/inflate64.cpp rombuild/unity.h rombuild/unity.cpp
   rombuild/aes.h rombuild/aes.cpp rombuild/msi.h rombuild/msi.cpp rombuild/package.h rombuild/package.cpp
   rombuild/pyinstaller.h rombuild/pyinstaller.cpp rombuild/partclone.h rombuild/partclone.cpp
   rombuild/choices.h rombuild/choices.cpp rombuild/custom_set.h rombuild/custom_set.cpp rombuild/spike2_tables.h
   rombuild/spike2_tables.cpp)
if(WIN32)
   list(APPEND _vpmu_sources platform_win.cpp app.manifest)
else()
   list(APPEND _vpmu_sources platform_posix.cpp)
   if(APPLE)
      list(APPEND _vpmu_sources platform_mac.mm)
   endif()
endif()
add_executable(vpmu_app WIN32 MACOSX_BUNDLE ${_vpmu_sources})
target_include_directories(vpmu_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${VPMU_ROOT}/src/libpinmame)
target_compile_definitions(vpmu_app PRIVATE VPMU_VERSION="${VPMU_VERSION}")
# A test build only: the update is read from a folder (VPMU_UPDATE_FROM) instead of GitHub. Never on in a release
option(VPMU_UPDATE_TEST "test build: VPMU_UPDATE_FROM names a folder that stands in for VPMU's latest release" OFF)
if(VPMU_UPDATE_TEST)
   target_compile_definitions(vpmu_app PRIVATE VPMU_UPDATE_TEST)
   message(WARNING "VPMU_UPDATE_TEST is on: a test build, not for a release")
endif()
# Add a game makes the sets of Spooky Pinball's and the other makers' PC games on Windows, and elsewhere only with this on:
# for Linux x64, whose library runs them (VPMU_SPOOKY_PROC, rombuild/sets.h). Off, it refuses their software in one line
option(VPMU_APP_SPOOKY_PROC "make the sets of Spooky Pinball's and the other makers' PC games too (Linux x64)" OFF)
if(VPMU_APP_SPOOKY_PROC)
   target_compile_definitions(vpmu_app PRIVATE VPMU_SPOOKY_PROC=1)
endif()
option(VPMU_APP_MACOS_TANK_BUILD "test Galactic Tank Force set construction on macOS" OFF)
if(VPMU_APP_MACOS_TANK_BUILD)
   if(NOT APPLE)
      message(FATAL_ERROR "VPMU_APP_MACOS_TANK_BUILD is intended for macOS test builds only")
   endif()
   target_compile_definitions(vpmu_app PRIVATE VPMU_MACOS_TANK_BUILD=1)
   # The ROM builder can offer to install the pinned standalone runtime. It is
   # a bundle resource, not a script resolved from the user's PATH.
   set(_vpmu_macos_python "${VPMU_ROOT}/scripts/proc/install-python314-macos.sh")
   set_source_files_properties("${_vpmu_macos_python}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
   target_sources(vpmu_app PRIVATE "${_vpmu_macos_python}")
endif()
# Barrels of Fun's games (FAST): the builder makes their sets, and Add a game lists them, only with this on, until a
# release's library runs them
option(VPMU_APP_FAST "make Barrels of Fun's sets and list their games in Add a game (a test, until a release runs them)" OFF)
if(VPMU_APP_FAST)
   target_compile_definitions(vpmu_app PRIVATE VPMU_FAST=1)
endif()
target_compile_features(vpmu_app PRIVATE cxx_std_20)
target_link_libraries(vpmu_app PRIVATE vpmu_imgui vpmu_zlib vpmu_lzma vpmu_zstd vpmu_spike2_devices SDL3::SDL3-static Threads::Threads)
set_target_properties(vpmu_app PROPERTIES
   CXX_STANDARD 20
   CXX_STANDARD_REQUIRED ON
   RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
)
if(MSVC)
   target_compile_options(vpmu_app PRIVATE /utf-8 /W3)
   target_compile_options(vpmu_imgui PRIVATE /utf-8)
   target_compile_definitions(vpmu_app PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()
if(WIN32)
   set_target_properties(vpmu_app PROPERTIES OUTPUT_NAME VPMU)
   target_link_libraries(vpmu_app PRIVATE winhttp version advapi32 ole32 shell32 uuid)
elseif(APPLE)
   set_target_properties(vpmu_app PROPERTIES
      OUTPUT_NAME VPMU
      MACOSX_BUNDLE_BUNDLE_NAME VPMU
      MACOSX_BUNDLE_GUI_IDENTIFIER io.github.vpmunleashed.vpmu
      MACOSX_BUNDLE_BUNDLE_VERSION ${VPMU_VERSION}
      MACOSX_BUNDLE_SHORT_VERSION_STRING ${VPMU_VERSION}
      MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
   )
   target_compile_options(vpmu_app PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
   target_link_libraries(vpmu_app PRIVATE "-framework Foundation")
else()
   set_target_properties(vpmu_app PROPERTIES OUTPUT_NAME vpmu)
   target_link_libraries(vpmu_app PRIVATE ${CMAKE_DL_LIBS})
endif()

# --- tests of finding VPX, choosing it and the update (tests/app_tests.cpp: how to run them), on request only
option(VPMU_APP_TESTS "build vpmu_app_tests" OFF)
if(VPMU_APP_TESTS)
   set(_vpmu_test_sources tests/app_tests.cpp common.cpp ini.cpp sha256.cpp vpx.cpp library.cpp customs.cpp checks.cpp update.cpp
      rombuild/sets.cpp rombuild/sets_data.cpp)
   if(WIN32)
      list(APPEND _vpmu_test_sources platform_win.cpp)
   else()
      list(APPEND _vpmu_test_sources platform_posix.cpp)
      if(APPLE)
         list(APPEND _vpmu_test_sources platform_mac.mm)
      endif()
   endif()
   add_executable(vpmu_app_tests ${_vpmu_test_sources})
   target_include_directories(vpmu_app_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${VPMU_ROOT}/src/libpinmame)
   target_compile_definitions(vpmu_app_tests PRIVATE VPMU_VERSION="${VPMU_VERSION}" VPMU_UPDATE_TEST)
   target_compile_features(vpmu_app_tests PRIVATE cxx_std_20)
   target_link_libraries(vpmu_app_tests PRIVATE Threads::Threads)
   set_target_properties(vpmu_app_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)
   if(MSVC)
      target_compile_options(vpmu_app_tests PRIVATE /utf-8 /W3)
      target_compile_definitions(vpmu_app_tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
   endif()
   if(WIN32)
      target_link_libraries(vpmu_app_tests PRIVATE winhttp version advapi32 ole32 shell32 uuid)
   elseif(APPLE)
      target_compile_options(vpmu_app_tests PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
      target_link_libraries(vpmu_app_tests PRIVATE "-framework Foundation")
   else()
      target_link_libraries(vpmu_app_tests PRIVATE ${CMAKE_DL_LIBS})
   endif()
endif()

# --- tests of the ROM builder on files they make themselves, no game's software (tests/rombuild_tests.cpp: how to
# run them), on request only. The builder's files are the app's: rombuild/ in _vpmu_sources
option(VPMU_ROMBUILD_TESTS "build vpmu_rombuild_tests" OFF)
if(VPMU_ROMBUILD_TESTS)
   set(_vpmu_rombuild_sources ${_vpmu_sources})
   list(FILTER _vpmu_rombuild_sources INCLUDE REGEX "^rombuild/")
   set(_vpmu_rombuild_test_sources tests/rombuild_tests.cpp tests/rombuild_fixtures.h common.cpp sha256.cpp ${_vpmu_rombuild_sources})
   if(WIN32)
      list(APPEND _vpmu_rombuild_test_sources platform_win.cpp)
   else()
      list(APPEND _vpmu_rombuild_test_sources platform_posix.cpp)
      if(APPLE)
         list(APPEND _vpmu_rombuild_test_sources platform_mac.mm)
      endif()
   endif()
   add_executable(vpmu_rombuild_tests ${_vpmu_rombuild_test_sources})
   target_include_directories(vpmu_rombuild_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
   target_compile_definitions(vpmu_rombuild_tests PRIVATE VPMU_VERSION="${VPMU_VERSION}")
   if(VPMU_APP_SPOOKY_PROC)
      target_compile_definitions(vpmu_rombuild_tests PRIVATE VPMU_SPOOKY_PROC=1)
   endif()
   if(VPMU_APP_MACOS_TANK_BUILD)
      target_compile_definitions(vpmu_rombuild_tests PRIVATE VPMU_MACOS_TANK_BUILD=1 VPMU_MACOS_RUNTIME_TEST=1)
   endif()
   if(VPMU_APP_FAST)
      target_compile_definitions(vpmu_rombuild_tests PRIVATE VPMU_FAST=1)
   endif()
   target_compile_features(vpmu_rombuild_tests PRIVATE cxx_std_20)
   target_link_libraries(vpmu_rombuild_tests PRIVATE vpmu_zlib vpmu_lzma vpmu_zstd vpmu_spike2_devices Threads::Threads)
   set_target_properties(vpmu_rombuild_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)
   if(MSVC)
      target_compile_options(vpmu_rombuild_tests PRIVATE /utf-8 /W3)
      target_compile_definitions(vpmu_rombuild_tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
   endif()
   if(WIN32)
      target_link_libraries(vpmu_rombuild_tests PRIVATE winhttp version advapi32 ole32 shell32 uuid)
   elseif(APPLE)
      target_compile_options(vpmu_rombuild_tests PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
      target_link_libraries(vpmu_rombuild_tests PRIVATE "-framework Foundation")
   else()
      target_link_libraries(vpmu_rombuild_tests PRIVATE ${CMAKE_DL_LIBS})
   endif()
endif()
