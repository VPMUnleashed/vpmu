# ---------------------------------------------------------------------------
#  Optional P-ROC subsystem (src/proc)
#
#  OFF by default. -DPINMAME_PROC=ON registers src/wpc/proc.c's games and the
#  P-ROC CPU, and builds the P-ROC and P3-ROC board model, its link to the
#  game's process and the start of the game's processes (proc_public.h) into
#  the PinMAME library. Beside the library: on Windows VPMU's stand-in for
#  FTDI's D2XX library, ftd2xx.dll (the game's own libpinproc loads it and
#  reaches the board through it; it also holds the video decoder for a game
#  that shows its videos itself), and the game's Python host, proc_host.py.
#  A game's Unity display runs under Spooky's host (spooky_host.exe:
#  -DPINMAME_SPOOKY=ON builds it). A game that is a Linux program of its own
#  (Pinball Brothers' Alien) runs under the ELF host, elf_host.exe beside the
#  library (64-bit Windows, MSVC): it loads the program and the libraries
#  of the machine's own system from the set and stands in for glibc and the
#  machine's devices (src/proc/elf). And pinproc.pyd, libpinproc's Python
#  module for the game's Python (Python 2.7, 64-bit): libpinproc and
#  pypinproc as their makers publish them (MIT; the commits Spooky's games
#  were made with), built against our ftd2xx.dll and Python 2.7's headers and
#  import library. Those come out of python.org's installer (fetched, its
#  SHA-256 checked, read by proc_msi_files: nothing is installed), or from
#  PINMAME_PROC_PYTHON27, a Python 2.7 that holds include/ and libs/.
#  PINMAME_PROC_PYTHON27_MSI: the installer when it is already here. Offline:
#  FETCHCONTENT_SOURCE_DIR_LIBPINPROC and _PYPINPROC, their sources. On
#  Windows the same module for a Python 3 game, pinproc.cp314-win_amd64.pyd
#  (Python 3.14, which Python 2.7 never loads): pypinproc's source, what it
#  calls of Python 2's C API named as Python 3 names it (src/proc/pinproc3)
#  and its types' heads written as Python 3's, against Python 3.14's headers and import library,
#  out of python.org's dev.msi of 3.14.11 (fetched and checked as the
#  installer is) or from PINMAME_PROC_PYTHON314; PINMAME_PROC_PYTHON314_MSI:
#  that dev.msi when it is already here.
#  On Linux libpinproc calls libftdi1: VPMU's stand-in for it (src/proc/ftdi)
#  is built into pinproc.so, against PINMAME_PROC_PYTHON27, VPMU's own build of
#  Python 2.7 (python.org publishes none for Linux; include/python2.7/), and
#  without one there is no pinproc.so. A Python 3 game's module there is
#  pinproc.cpython-314-x86_64-linux-gnu.so, against PINMAME_PROC_PYTHON314,
#  VPMU's own build of Python 3.14 (include/python3.14/; without one there is
#  none). scripts/proc has the two builds. On Linux the video decoder is
#  FFmpeg's, looked up when a video plays (nothing linked): libvpmu_video.so
#  holds it for a game that shows its videos itself, beside the library. It is
#  compiled for each version of FFmpeg in _PINMAME_PROC_FFMPEG, against
#  the headers out of that release (fetched, its SHA-256 checked, nothing else
#  taken; PINMAME_PROC_FFMPEG_TARBALL: the releases that are already here). The
#  board and its link: Windows, Linux and macOS; the stand-in, the module and the start of the game's processes:
#  Windows and Linux (macOS not yet).
#
#  The subsystem is its own OBJECT library (C++17), like Spooky's.
#
#  Usage in a top-level CMakeLists:
#      include(${CMAKE_SOURCE_DIR}/cmake/proc.cmake)
#      pinmame_enable_proc(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_PROC "Build the P-ROC subsystem (src/proc)" OFF)
option(PINMAME_PROC_MACOS_PYTHON314 "Build the experimental macOS Python 3.14 P-ROC module" OFF)
set(PINMAME_PROC_MACOS_TEST_PYTHON "" CACHE FILEPATH "Python interpreter with PyYAML and oscpy for the experimental macOS host test")
set(PINMAME_PROC_PYTHON27 "" CACHE PATH "A Python 2.7 (64-bit) for pinproc: Windows, one holding include/ and libs/python27.lib (empty: python.org's installer's); Linux, VPMU's own build holding include/python2.7/ (empty: no pinproc.so)")
set(PINMAME_PROC_PYTHON27_MSI "" CACHE FILEPATH "python-2.7.18.amd64.msi, already downloaded; empty: fetched from python.org")
set(PINMAME_PROC_PYTHON314 "" CACHE PATH "A Python 3.14 (64-bit) for a Python 3 game's pinproc: Windows, one holding include/ and libs/python314.lib (empty: python.org's dev.msi's); Linux, VPMU's own build holding include/python3.14/ (empty: no module for Python 3)")
set(PINMAME_PROC_PYTHON314_MSI "" CACHE FILEPATH "Python 3.14.11's dev.msi (amd64), already downloaded; empty: fetched from python.org")

set(PINMAME_PROC_FFMPEG_TARBALL "" CACHE STRING "Linux: FFmpeg's releases (_PINMAME_PROC_FFMPEG), already downloaded, a list of files under their own names (their headers, for the video decoder); one that is not in it is fetched from ffmpeg.org")

# Linux: the versions of FFmpeg the video decoder is compiled for, oldest first: the major version, the release its headers
# are taken from, and that release's SHA-256. A further version is one more line here
set(_PINMAME_PROC_FFMPEG
   "7 7.1.5 de668509caf9e35e3cd162473441fdb29538c6d96ed080292b3cf9e6fc5d558f"
   "8 8.0.1 05ee0b03119b45c0bdb4df654b96802e909e0a752f72e4fe3794f487229e5a41"
   "9 9.1 1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433"
)

set(_PINMAME_PROC_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})
include(${_PINMAME_PROC_LIST_DIR}/vpmu_common.cmake)   # vpmu_common_attach()
# the ELF host's calls between the Linux program and Windows (src/proc/elf/elf_abi.asm); a language is enabled at
# file scope
if(PINMAME_PROC AND MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
   enable_language(ASM_MASM)
endif()

set(_PINMAME_PROC_SOURCES
   src/proc/av/av_audio.cpp
   src/proc/av/av_decode.c
   src/proc/av/av_display.cpp
   src/proc/av/av_draw.cpp
   src/proc/av/av_files.cpp
   src/proc/av/av_scene.cpp
   src/proc/av/av_video.cpp
   src/proc/av/av_video_ffmpeg.cpp
   src/proc/proc_av.cpp
   src/proc/proc_board.cpp
   src/proc/proc_game.cpp
   src/proc/proc_link.cpp
   src/proc/proc_pinmame.cpp
)

function(_pinmame_proc_add_libraries reference_target)
   list(TRANSFORM _PINMAME_PROC_SOURCES PREPEND ${_PINMAME_PROC_LIST_DIR}/../)
   add_library(proc OBJECT ${_PINMAME_PROC_SOURCES})
   set_target_properties(proc PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
   if(MSVC)
      get_target_property(_rt ${reference_target} MSVC_RUNTIME_LIBRARY)
      if(_rt)
         set_target_properties(proc PROPERTIES MSVC_RUNTIME_LIBRARY "${_rt}")
      endif()
      target_compile_options(proc PRIVATE /EHsc /W4 /wd4100 /Zc:__cplusplus)
      target_compile_definitions(proc PRIVATE _CRT_SECURE_NO_WARNINGS)
   endif()

   # the USB chip's library, as libpinproc on Windows loads it: our own, beside the PinMAME library
   if(WIN32)
      # with the video decoder a game that shows its videos itself gets their frames from (host_video.cpp), and the
      # volume of one that plays its sounds itself (host_volume.cpp)
      add_library(proc_ftd2xx SHARED ${_PINMAME_PROC_LIST_DIR}/../src/proc/ftd2xx/ftd2xx_vpmu.cpp
         ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/host_video.cpp
         ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/host_sound.cpp
         ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/host_volume.cpp
         ${_PINMAME_PROC_LIST_DIR}/../src/proc/av/av_video.cpp)
      set_target_properties(proc_ftd2xx PROPERTIES
         OUTPUT_NAME ftd2xx
         CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
         RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      )
      if(MSVC)
         # no runtime to install beside it
         set_target_properties(proc_ftd2xx PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
         target_compile_options(proc_ftd2xx PRIVATE /EHsc /W4 /Zc:__cplusplus)
         target_compile_definitions(proc_ftd2xx PRIVATE _CRT_SECURE_NO_WARNINGS)
      endif()
      target_link_libraries(proc_ftd2xx PRIVATE ws2_32 ole32)
      if(CMAKE_SIZEOF_VOID_P EQUAL 8)
         _pinmame_proc_add_pinproc()
      endif()
      # and a 32-bit one, for a maker's 32-bit program the game runs (Bride of Pinbot 2.0's PinMAME): ftd2xx32.dll
      # beside the library, which Add a game puts beside that program as FTD2XX.dll. Visual Studio builds it for
      # Win32 as a project of its own; another generator (one compiler, one architecture) leaves it out
      if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_GENERATOR MATCHES "^Visual Studio" AND NOT TARGET proc_ftd2xx_x86)
         include(ExternalProject)
         ExternalProject_Add(proc_ftd2xx_x86
            SOURCE_DIR ${_PINMAME_PROC_LIST_DIR}/../src/proc/ftd2xx/x86
            BINARY_DIR ${CMAKE_BINARY_DIR}/proc_ftd2xx_x86
            CMAKE_GENERATOR ${CMAKE_GENERATOR}
            CMAKE_GENERATOR_PLATFORM Win32
            CMAKE_ARGS -DVPMU_FTD2XX_X86_BUILD=${CMAKE_BINARY_DIR}
            BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG>
            INSTALL_COMMAND ""
            BUILD_ALWAYS ON
            BUILD_BYPRODUCTS ${CMAKE_BINARY_DIR}/$<CONFIG>/ftd2xx32.dll)
      elseif(NOT TARGET proc_ftd2xx_x86)
         message(STATUS "P-ROC: no 32-bit ftd2xx.dll (it needs Visual Studio's generator): a maker's 32-bit program finds no board")
      endif()
      # the ELF host: a game's Linux program, run here with its machine's own libraries (src/proc/elf)
      if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
         set(_elf ${_PINMAME_PROC_LIST_DIR}/../src/proc/elf)
         add_executable(proc_elf_host ${_elf}/elf_main.cpp ${_elf}/elf_loader.cpp ${_elf}/elf_thunk.cpp ${_elf}/elf_abi.asm
            ${_elf}/elf_libc_core.cpp ${_elf}/elf_libc_math.cpp ${_elf}/elf_libc_thread.cpp ${_elf}/elf_files.cpp
            ${_elf}/elf_stdio.cpp ${_elf}/elf_ftdi.cpp ${_elf}/elf_sdl.cpp ${_elf}/elf_dsp.cpp
            ${_elf}/elf_libc_more.cpp ${_elf}/elf_libc_newer.cpp ${_elf}/elf_pthsem.cpp ${_elf}/elf_pth_time.asm ${_elf}/elf_profile.cpp
            ${_elf}/elf_sdl_blit.cpp
            ${_elf}/elf_sdl_pictures.cpp
            # for a program whose set has no SDL2, GStreamer or libgcc_s: American Pinball's display program
            ${_elf}/elf_av_sdl.cpp ${_elf}/elf_av_video.cpp ${_elf}/elf_epoll.cpp ${_elf}/elf_unwind.cpp
            ${_PINMAME_PROC_LIST_DIR}/../src/proc/av/av_video.cpp ${_PINMAME_PROC_LIST_DIR}/../src/vpmu_common/vpmu_image.cpp)
         set_target_properties(proc_elf_host PROPERTIES
            OUTPUT_NAME elf_host
            CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
            # no runtime to install beside it
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
         )
         target_compile_options(proc_elf_host PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/EHsc /W4 /wd4100 /Zc:__cplusplus /utf-8>)
         target_compile_definitions(proc_elf_host PRIVATE _CRT_SECURE_NO_WARNINGS)
         # its own thread is small: the program runs on one with a Linux-sized stack
         target_link_options(proc_elf_host PRIVATE /STACK:1048576,1048576)
         target_link_libraries(proc_elf_host PRIVATE ws2_32 bcrypt synchronization winmm ole32)
      endif()
   elseif(UNIX AND NOT APPLE)
      # the USB chip's library, as libpinproc on Linux calls it (libftdi1): our own, built into pinproc.so
      add_library(proc_ftdi STATIC ${_PINMAME_PROC_LIST_DIR}/../src/proc/ftdi/ftdi_vpmu.cpp)
      target_include_directories(proc_ftdi PUBLIC ${_PINMAME_PROC_LIST_DIR}/../src/proc/ftdi)
      set_target_properties(proc_ftdi PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
      target_compile_options(proc_ftdi PRIVATE -Wall -Wextra)
      # preloaded under a game that is a Linux program of its own (Pinball Brothers' Alien), run natively: its windows'
      # pictures and its /dev/dsp for VPMU (src/proc/host/proc_native_linux.cpp), beside the PinMAME library
      add_library(proc_native SHARED ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/proc_native_linux.cpp)
      set_target_properties(proc_native PROPERTIES
         CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
         CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
         LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      )
      target_compile_options(proc_native PRIVATE -Wall -Wextra)
      # the program's own C++ runtime may be older than ours: ours inside it
      target_link_options(proc_native PRIVATE -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--no-undefined
         -Wl,--version-script=${_PINMAME_PROC_LIST_DIR}/../src/proc/host/proc_native_linux.map)
      set_property(TARGET proc_native APPEND PROPERTY LINK_DEPENDS ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/proc_native_linux.map)
      target_link_libraries(proc_native PRIVATE ${CMAKE_DL_LIBS} rt pthread)
      # the video decoder (FFmpeg's), and the library that holds it for a game that shows its videos itself
      # (host_video.cpp; proc_host.py loads it), beside the PinMAME library; and the volume of one that plays its
      # sounds itself (host_volume.cpp)
      find_package(Threads REQUIRED)
      set(_av ${_PINMAME_PROC_LIST_DIR}/../src/proc/av)
      add_library(proc_video SHARED ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/host_video.cpp
         ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/host_volume.cpp ${_av}/av_video.cpp ${_av}/av_video_ffmpeg.cpp)
      set_target_properties(proc_video PROPERTIES
         OUTPUT_NAME vpmu_video
         CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
         LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      )
      target_compile_options(proc_video PRIVATE -Wall -Wextra)
      target_link_options(proc_video PRIVATE -Wl,--no-undefined)
      target_link_libraries(proc_video PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
      _pinmame_proc_add_ffmpeg(proc proc_video)
      _pinmame_proc_ffmpeg_objects(proc_video)
      if(PINMAME_PROC_PYTHON27)
         _pinmame_proc_add_pinproc()
      else()
         message(STATUS "P-ROC: no PINMAME_PROC_PYTHON27 (VPMU's Python 2.7 for Linux), so no pinproc.so: a P-ROC game finds no board")
      endif()
   elseif(APPLE AND PINMAME_PROC_MACOS_PYTHON314)
      include(${_PINMAME_PROC_LIST_DIR}/proc_macos.cmake)
      pinmame_add_macos_pinproc314()
   endif()
endfunction()

# Linux: the half of the video decoder that touches FFmpeg (av_ffmpeg.cpp), an object library proc_ffmpeg<major> for each
# version whose headers are here, and the list of them for the half without (av_video_ffmpeg.cpp), which the targets given
# have. None: they are built without a decoder (videos do not play then)
function(_pinmame_proc_add_ffmpeg)
   # a release that is named is wanted: one that is not there, is not in the list or is another file ends the configure
   foreach(_t ${PINMAME_PROC_FFMPEG_TARBALL})
      get_filename_component(_n ${_t} NAME)
      set(_want "")
      foreach(_f ${_PINMAME_PROC_FFMPEG})
         string(REPLACE " " ";" _f ${_f})
         list(GET _f 1 _ver)
         if(_n STREQUAL "ffmpeg-${_ver}.tar.xz")
            list(GET _f 2 _want)
         endif()
      endforeach()
      if(NOT EXISTS ${_t})
         message(FATAL_ERROR "PINMAME_PROC_FFMPEG_TARBALL: there is no ${_t}")
      elseif(NOT _want)
         message(FATAL_ERROR "PINMAME_PROC_FFMPEG_TARBALL: ${_t} is not one of the releases the video decoder is compiled for (_PINMAME_PROC_FFMPEG)")
      endif()
      file(SHA256 ${_t} _got)
      if(NOT _got STREQUAL _want)
         message(FATAL_ERROR "PINMAME_PROC_FFMPEG_TARBALL: ${_t} is not ffmpeg.org's ${_n} (its SHA-256 differs)")
      endif()
   endforeach()
   set(_builds "")
   set(_with "")
   set(_without "")
   foreach(_f ${_PINMAME_PROC_FFMPEG})
      string(REPLACE " " ";" _f ${_f})
      list(GET _f 0 _major)
      list(GET _f 1 _ver)
      list(GET _f 2 _sha256)
      _pinmame_proc_ffmpeg_headers(${_ver} ${_sha256} _inc)
      if(NOT _inc)
         list(APPEND _without ${_major})
         continue()
      endif()
      add_library(proc_ffmpeg${_major} OBJECT ${_PINMAME_PROC_LIST_DIR}/../src/proc/av/av_ffmpeg.cpp)
      set_target_properties(proc_ffmpeg${_major} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
      target_compile_options(proc_ffmpeg${_major} PRIVATE -Wall -Wextra)
      target_include_directories(proc_ffmpeg${_major} SYSTEM PRIVATE ${_inc})
      target_compile_definitions(proc_ffmpeg${_major} PRIVATE VPMU_FFMPEG=${_major})
      string(APPEND _builds "VPMU_FF(${_major})\n")
      list(APPEND _with ${_ver})
   endforeach()
   # a release's build script looks for this line
   string(REPLACE ";" ", " _with "${_with}")
   if(NOT _with)
      set(_with none)
   endif()
   message(STATUS "FFmpeg versions built in: ${_with}")
   if(_without)
      string(REPLACE ";" ", " _without "${_without}")
      message(WARNING "P-ROC: the video decoder is built without FFmpeg ${_without}: on a system that has no other version a game's videos do not play")
   endif()
   if(NOT _builds)
      return()
   endif()
   set(_dir ${CMAKE_BINARY_DIR}/_deps/ffmpeg)
   file(GENERATE OUTPUT ${_dir}/vpmu_ffmpeg_builds.h CONTENT "${_builds}")
   foreach(_t ${ARGN})
      target_include_directories(${_t} PRIVATE ${_dir})
      target_compile_definitions(${_t} PRIVATE VPMU_PROC_FFMPEG=1)
   endforeach()
endfunction()

# those object libraries' objects, for a library that holds the decoder
function(_pinmame_proc_ffmpeg_objects target)
   foreach(_f ${_PINMAME_PROC_FFMPEG})
      string(REGEX MATCH "^[0-9]+" _major ${_f})
      if(TARGET proc_ffmpeg${_major})
         target_sources(${target} PRIVATE $<TARGET_OBJECTS:proc_ffmpeg${_major}>)
      endif()
   endforeach()
endfunction()

# one release of FFmpeg's headers: the release, given or fetched, its SHA-256 checked, and libavcodec's, libavformat's,
# libavutil's and libswscale's headers taken out of it, nothing else. Sets out_var to the folder that holds them, or to ""
# when the release is not to be had
function(_pinmame_proc_ffmpeg_headers version sha256 out_var)
   set(${out_var} "" PARENT_SCOPE)
   set(_dir ${CMAKE_BINARY_DIR}/_deps/ffmpeg)
   set(_name ffmpeg-${version}.tar.xz)
   set(_inc ${_dir}/ffmpeg-${version})
   if(NOT EXISTS ${_inc}/libavutil/avconfig.h)
      set(_tar "")
      foreach(_t ${PINMAME_PROC_FFMPEG_TARBALL})
         get_filename_component(_n ${_t} NAME)
         if(_n STREQUAL _name)
            set(_tar ${_t})
         endif()
      endforeach()
      if(NOT _tar)
         set(_tar ${_dir}/${_name})
         if(NOT EXISTS ${_tar})
            message(STATUS "P-ROC: fetching ${_name} from ffmpeg.org (its headers, for the video decoder)")
            file(DOWNLOAD https://ffmpeg.org/releases/${_name} ${_tar} TLS_VERIFY ON INACTIVITY_TIMEOUT 60 STATUS _st)
            list(GET _st 0 _code)
            if(NOT _code EQUAL 0)
               file(REMOVE ${_tar})
               message(STATUS "P-ROC: ${_name} could not be fetched (${_st}); PINMAME_PROC_FFMPEG_TARBALL takes the file, fetched elsewhere")
               return()
            endif()
         endif()
      endif()
      file(SHA256 ${_tar} _got)
      if(NOT _got STREQUAL sha256)
         file(RENAME ${_tar} ${_tar}.bad)   # one that was fetched: those that are given are checked already
         message(FATAL_ERROR "What came for ffmpeg.org's ${_name} is another file (its SHA-256 differs): ${_tar}.bad")
      endif()
      set(_pick "")
      foreach(_l avcodec avformat avutil swscale)
         list(APPEND _pick ffmpeg-${version}/lib${_l}/*.h)
      endforeach()
      file(REMOVE_RECURSE ${_inc})
      file(ARCHIVE_EXTRACT INPUT ${_tar} DESTINATION ${_dir} PATTERNS ${_pick})
      # the one header FFmpeg's own configure writes (x86-64, ARM64)
      file(WRITE ${_inc}/libavutil/avconfig.h "#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n")
   endif()
   set(${out_var} ${_inc} PARENT_SCOPE)
endfunction()

# pinproc.pyd (Windows, 64-bit) or pinproc.so (Linux): libpinproc and pypinproc, untouched, against our
# ftd2xx.dll or libftdi1 stand-in and Python 2.7
function(_pinmame_proc_add_pinproc)
   include(FetchContent)
   # SOURCE_SUBDIR: their own build files are not run
   FetchContent_Declare(libpinproc
      URL https://github.com/preble/libpinproc/archive/bd0046c14467802722f4a64637c75b1584a07876.tar.gz
      URL_HASH SHA256=e70b12bbaadde4aafbe3c9cc1a871571e3a6f5b9f9580c9cd3404d64eff9bf24
      DOWNLOAD_EXTRACT_TIMESTAMP ON
      SOURCE_SUBDIR _not_built_by_cmake
   )
   FetchContent_Declare(pypinproc
      URL https://github.com/preble/pypinproc/archive/9f6c0d7ecc97cf217c304eb54f65aa2686e4386f.tar.gz
      URL_HASH SHA256=413f16450f15adc6515ebf2ca3734449edf7d92c0f073ea372a5caf8730e7947
      DOWNLOAD_EXTRACT_TIMESTAMP ON
      SOURCE_SUBDIR _not_built_by_cmake
   )
   FetchContent_MakeAvailable(libpinproc pypinproc)
   set(_lp ${libpinproc_SOURCE_DIR})
   set(_pp ${pypinproc_SOURCE_DIR})
   set(_src ${_PINMAME_PROC_LIST_DIR}/../src)

   # Python 2.7's headers and import library
   if(NOT WIN32)
      set(_py ${PINMAME_PROC_PYTHON27})
      if(NOT EXISTS ${_py}/include/python2.7/Python.h)
         message(FATAL_ERROR "PINMAME_PROC_PYTHON27 (${_py}) has no include/python2.7/Python.h")
      endif()
      add_custom_target(proc_python27)
   elseif(PINMAME_PROC_PYTHON27)
      set(_py ${PINMAME_PROC_PYTHON27})
      if(NOT EXISTS ${_py}/include/Python.h OR NOT EXISTS ${_py}/libs/python27.lib)
         message(FATAL_ERROR "PINMAME_PROC_PYTHON27 (${_py}) has no include/Python.h or libs/python27.lib")
      endif()
      add_custom_target(proc_python27)
   else()
      set(_msi_sha256 b74a3afa1e0bf2a6fc566a7b70d15c9bfabba3756fb077797d16fffa27800c05)
      set(_msi ${PINMAME_PROC_PYTHON27_MSI})
      if(NOT _msi)
         set(_msi ${CMAKE_BINARY_DIR}/_deps/python27/python-2.7.18.amd64.msi)
         if(NOT EXISTS ${_msi})
            message(STATUS "P-ROC: fetching python-2.7.18.amd64.msi from python.org (pinproc.pyd's headers)")
            file(DOWNLOAD https://www.python.org/ftp/python/2.7.18/python-2.7.18.amd64.msi ${_msi}
               EXPECTED_HASH SHA256=${_msi_sha256} TLS_VERIFY ON STATUS _st)
         endif()
      endif()
      file(SHA256 ${_msi} _got)
      if(NOT _got STREQUAL _msi_sha256)
         message(FATAL_ERROR "${_msi} is not python.org's python-2.7.18.amd64.msi (its SHA-256 differs)")
      endif()
      set(_py ${CMAKE_BINARY_DIR}/_deps/python27/files)
      _pinmame_proc_msi_tool()
      add_custom_command(OUTPUT ${_py}/include/Python.h ${_py}/libs/python27.lib
         COMMAND proc_msi_files ${_msi} ${_py} include/ libs/python27.lib LICENSE.txt
         DEPENDS proc_msi_files ${_msi}
         COMMENT "Python 2.7's headers and import library, out of python.org's installer"
         VERBATIM)
      add_custom_target(proc_python27 DEPENDS ${_py}/include/Python.h ${_py}/libs/python27.lib)
   endif()

   # Python 3.14's headers and import library (Windows), for a Python 3 game's module
   if(WIN32 AND PINMAME_PROC_PYTHON314)
      set(_py3 ${PINMAME_PROC_PYTHON314})
      if(NOT EXISTS ${_py3}/include/Python.h OR NOT EXISTS ${_py3}/libs/python314.lib)
         message(FATAL_ERROR "PINMAME_PROC_PYTHON314 (${_py3}) has no include/Python.h or libs/python314.lib")
      endif()
      add_custom_target(proc_python314)
   elseif(WIN32)
      set(_dev_sha256 e5e730ad0fb93fabcfb3fe271afbffd31c924df70dd917ab565c141e9dcdb91b)
      set(_dev ${PINMAME_PROC_PYTHON314_MSI})
      if(NOT _dev)
         set(_dev ${CMAKE_BINARY_DIR}/_deps/python314/dev.msi)
         if(NOT EXISTS ${_dev})
            message(STATUS "P-ROC: fetching Python 3.14.11's dev.msi from python.org (pinproc's headers for Python 3)")
            file(DOWNLOAD https://www.python.org/ftp/python/3.14.11/amd64/dev.msi ${_dev}
               EXPECTED_HASH SHA256=${_dev_sha256} TLS_VERIFY ON STATUS _st)
         endif()
      endif()
      file(SHA256 ${_dev} _got)
      if(NOT _got STREQUAL _dev_sha256)
         message(FATAL_ERROR "${_dev} is not python.org's dev.msi of Python 3.14.11 (its SHA-256 differs)")
      endif()
      set(_py3 ${CMAKE_BINARY_DIR}/_deps/python314/files)
      _pinmame_proc_msi_tool()
      add_custom_command(OUTPUT ${_py3}/include/Python.h ${_py3}/libs/python314.lib
         COMMAND proc_msi_files ${_dev} ${_py3} include/ libs/python314.lib
         DEPENDS proc_msi_files ${_dev}
         COMMENT "Python 3.14's headers and import library, out of python.org's dev.msi"
         VERBATIM)
      add_custom_target(proc_python314 DEPENDS ${_py3}/include/Python.h ${_py3}/libs/python314.lib)
   endif()

   set(_with_py3 ${WIN32})
   if(NOT WIN32 AND PINMAME_PROC_PYTHON314)   # Linux: VPMU's own build of Python 3.14, its headers
      set(_py3 ${PINMAME_PROC_PYTHON314})
      if(NOT EXISTS ${_py3}/include/python3.14/Python.h)
         message(FATAL_ERROR "PINMAME_PROC_PYTHON314 (${_py3}) has no include/python3.14/Python.h")
      endif()
      set(_with_py3 ON)
   elseif(NOT WIN32)
      message(STATUS "P-ROC: no PINMAME_PROC_PYTHON314 (VPMU's Python 3.14 for Linux), so no pinproc for it: Galactic Tank Force finds no board")
   endif()

   # libpinproc, its FTDI calls to our ftd2xx.dll (Windows) or our libftdi1 stand-in (Linux)
   add_library(proc_libpinproc STATIC ${_lp}/src/pinproc.cpp ${_lp}/src/PRDevice.cpp ${_lp}/src/PRHardware.cpp)
   # pypinproc, the module
   add_library(proc_pinproc MODULE ${_pp}/pypinproc.cpp ${_pp}/dmdutil.cpp ${_pp}/dmd.c)
   add_dependencies(proc_pinproc proc_python27)
   if(WIN32)
      set(_module pinproc.pyd)
      target_include_directories(proc_libpinproc PUBLIC ${_lp}/include PRIVATE ${_src}/proc/ftd2xx)
      target_include_directories(proc_pinproc PRIVATE ${_py}/include)
      target_link_directories(proc_pinproc PRIVATE ${_py}/libs)   # pyconfig.h asks for python27.lib
      target_link_libraries(proc_pinproc PRIVATE proc_libpinproc proc_ftd2xx)
   else()
      # Python's symbols come from the program that loads the module (VPMU's Python is one static program)
      set(_module pinproc.so)
      target_include_directories(proc_libpinproc PUBLIC ${_lp}/include)
      target_include_directories(proc_pinproc PRIVATE ${_py}/include/python2.7)
      target_link_libraries(proc_libpinproc PRIVATE proc_ftdi)
      target_link_libraries(proc_pinproc PRIVATE proc_libpinproc proc_ftdi)
      set_target_properties(proc_libpinproc PROPERTIES POSITION_INDEPENDENT_CODE ON)
      # Python finds the module by its init function: seen from outside, as Python's own modules are (the
      # tree builds with hidden symbols)
      set_target_properties(proc_pinproc PROPERTIES C_VISIBILITY_PRESET default CXX_VISIBILITY_PRESET default)
      # their code is C++ of 2009 and C: string literals as char *, unused results
      target_compile_options(proc_libpinproc PRIVATE -Wno-write-strings -Wno-unused-result)
      target_compile_options(proc_pinproc PRIVATE -Wno-write-strings -Wno-unused-result -fno-strict-aliasing)
   endif()
   if(_with_py3)
      # the same module for a Python 3 game: pypinproc's source, with pinproc3.h before each of its C++ files and
      # pinproc3.cpp's start. Python 3 looks for pinproc.cp314-win_amd64.pyd before pinproc.pyd (Linux:
      # pinproc.cpython-314-x86_64-linux-gnu.so before pinproc.so)
      # Its two C++ files are copied here with what no name can stand in for written as Python 3 writes it: a
      # type's head (PyVarObject_HEAD_INIT, where Python 2's PyObject_HEAD_INIT is followed by ob_size) and an
      # object's type (Py_TYPE). Each change is where it was, or the build stops
      set(_pp3 ${CMAKE_BINARY_DIR}/_deps/pinproc3)
      foreach(_f pypinproc.cpp dmdutil.cpp)
         file(READ ${_pp}/${_f} _c)
         string(REGEX MATCHALL "PyObject_HEAD_INIT\\(NULL\\)[ \t\r\n]*0," _heads "${_c}")
         string(REGEX MATCHALL "self->ob_type->tp_free" _types "${_c}")
         list(LENGTH _heads _nh)
         list(LENGTH _types _nt)
         if(NOT _nh EQUAL 1 OR NOT _nt EQUAL 1)
            message(FATAL_ERROR "pypinproc's ${_f} is not as it was (${_nh} type heads, ${_nt} type lookups): check pinproc3")
         endif()
         string(REGEX REPLACE "PyObject_HEAD_INIT\\(NULL\\)[ \t\r\n]*0," "PyVarObject_HEAD_INIT(NULL, 0)" _c "${_c}")
         string(REPLACE "self->ob_type->tp_free" "Py_TYPE(self)->tp_free" _c "${_c}")
         set(_old "")
         if(EXISTS ${_pp3}/${_f})
            file(READ ${_pp3}/${_f} _old)
         endif()
         if(NOT _old STREQUAL _c)
            file(WRITE ${_pp3}/${_f} "${_c}")
         endif()
      endforeach()
      add_library(proc_pinproc314 MODULE ${_pp3}/pypinproc.cpp ${_pp3}/dmdutil.cpp ${_pp}/dmd.c ${_src}/proc/pinproc3/pinproc3.cpp)
      target_include_directories(proc_pinproc314 PRIVATE ${_src}/proc/pinproc3 ${_pp})
      if(WIN32)
         set(_module3 pinproc.cp314-win_amd64.pyd)
         add_dependencies(proc_pinproc314 proc_python314)
         target_include_directories(proc_pinproc314 PRIVATE ${_py3}/include)
         target_link_directories(proc_pinproc314 PRIVATE ${_py3}/libs)   # pyconfig.h asks for python314.lib
         target_link_libraries(proc_pinproc314 PRIVATE proc_libpinproc proc_ftd2xx)
         target_compile_options(proc_pinproc314 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/FI${_src}/proc/pinproc3/pinproc3.h>)
      else()
         # Python's own functions come from the program that loads the module, as pinproc.so's do
         set(_module3 pinproc.cpython-314-x86_64-linux-gnu.so)
         target_include_directories(proc_pinproc314 PRIVATE ${_py3}/include/python3.14)
         target_link_libraries(proc_pinproc314 PRIVATE proc_libpinproc proc_ftdi)
         target_compile_options(proc_pinproc314 PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${_src}/proc/pinproc3/pinproc3.h>"
            -Wno-write-strings -Wno-unused-result -fno-strict-aliasing)
      endif()
      string(REPLACE "pinproc" "" _suffix3 ${_module3})
      set_target_properties(proc_pinproc314 PROPERTIES
         OUTPUT_NAME pinproc PREFIX "" SUFFIX ${_suffix3} ARCHIVE_OUTPUT_NAME pinproc314 PDB_NAME pinproc314
         LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
         RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      )
   endif()
   string(REPLACE "pinproc" "" _suffix ${_module})
   set_target_properties(proc_pinproc PROPERTIES
      OUTPUT_NAME pinproc PREFIX "" SUFFIX ${_suffix}
      LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
   )
   set(_targets proc_libpinproc proc_pinproc)
   if(_with_py3)
      list(APPEND _targets proc_pinproc314)
   endif()
   foreach(_t ${_targets})
      # no runtime to install beside it, and never Python's debug build (_DEBUG would ask for python27_d). Their
      # code is C++ of 2009 (string literals as char *): C++14, not strict
      set_target_properties(${_t} PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON)
      if(MSVC)
         target_compile_options(${_t} PRIVATE /EHsc /W1 /O2 /permissive)
         target_compile_definitions(${_t} PRIVATE _CRT_SECURE_NO_WARNINGS)
      endif()
   endforeach()
   # their notices, as their sources give them: libpinproc's header, pypinproc's README
   file(READ ${_lp}/include/pinproc.h _h)
   string(FIND "${_h}" "*/" _end)
   if(_end GREATER 0)
      math(EXPR _end "${_end} + 2")
      string(SUBSTRING "${_h}" 0 ${_end} _lp_notice)
   endif()
   string(FIND "${_lp_notice}" "The MIT License" _mit)
   file(READ ${_pp}/README.markdown _r)
   string(FIND "${_r}" "## License" _at)
   if(_at LESS 0 OR _mit LESS 0)
      message(FATAL_ERROR "libpinproc's or pypinproc's licence notice is not where it was: check them")
   endif()
   string(SUBSTRING "${_r}" ${_at} -1 _pp_notice)
   file(WRITE ${CMAKE_BINARY_DIR}/_deps/${_module}.LICENSE.txt
      "${_module} is libpinproc (https://github.com/preble/libpinproc, bd0046c) and pypinproc\n"
      "(https://github.com/preble/pypinproc, 9f6c0d7), built unchanged.\n\nlibpinproc:\n\n${_lp_notice}\n\npypinproc:\n\n${_pp_notice}")
   add_custom_command(TARGET proc_pinproc POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/${_module}.LICENSE.txt $<TARGET_FILE_DIR:proc_pinproc>
      VERBATIM)
   if(_with_py3)
      file(WRITE ${CMAKE_BINARY_DIR}/_deps/${_module3}.LICENSE.txt
         "${_module3} is libpinproc (https://github.com/preble/libpinproc, bd0046c) and pypinproc\n"
         "(https://github.com/preble/pypinproc, 9f6c0d7), built for Python 3: VPMU's src/proc/pinproc3 names the Python 2\n"
         "calls pypinproc makes as Python 3 names them, and its types' heads are written as Python 3 writes them.\n\nlibpinproc:\n\n${_lp_notice}\n\npypinproc:\n\n${_pp_notice}")
      add_custom_command(TARGET proc_pinproc314 POST_BUILD
         COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/${_module3}.LICENSE.txt
            $<TARGET_FILE_DIR:proc_pinproc314>
         VERBATIM)
   endif()
endfunction()

# the ROM builder's MSI reader, with zlib's inflate: Python's headers and import libraries out of python.org's
# packages, at build time (made once)
function(_pinmame_proc_msi_tool)
   if(TARGET proc_msi_files)
      return()
   endif()
   set(_src ${_PINMAME_PROC_LIST_DIR}/../src)
   set(_z ${_PINMAME_PROC_LIST_DIR}/../ext/zlib)
   add_executable(proc_msi_files ${_src}/proc/tools/msi_files.cpp ${_src}/vpmu-app/rombuild/msi.cpp
      ${_z}/adler32.c ${_z}/crc32.c ${_z}/inffast.c ${_z}/inflate.c ${_z}/inftrees.c ${_z}/zutil.c)
   target_include_directories(proc_msi_files PRIVATE ${_src}/vpmu-app/rombuild ${_src}/vpmu-app ${_z})
   set_target_properties(proc_msi_files PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
      MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
   target_compile_definitions(proc_msi_files PRIVATE _CRT_SECURE_NO_WARNINGS)
endfunction()

function(pinmame_enable_proc target)
   if(NOT PINMAME_PROC)
      return()
   endif()
   if(NOT TARGET proc)
      _pinmame_proc_add_libraries(${target})
   endif()
   # src/wpc/proc.c is PinMAME's half - machine driver, CPU interface, game data, I/O - built with the
   # consumer's own settings, wrapped in #if HAS_PROC as src/wpc/driver.c and src/cpuintrf.c test as well
   # src/proc/proc_original.cpp is built with them too: it speaks VPX's plugin API, whose headers need the library's C++
   target_sources(${target} PRIVATE
      ${_PINMAME_PROC_LIST_DIR}/../src/wpc/proc.c
      ${_PINMAME_PROC_LIST_DIR}/../src/proc/proc_original.cpp
      $<TARGET_OBJECTS:proc>
   )
   _pinmame_proc_ffmpeg_objects(${target})
   vpmu_common_attach(${target})   # the display's pictures (src/proc/av/av_draw.cpp)
   # the game's Python host, beside the library that starts it: when the library is built, and again whenever
   # the host changes (an edit to it alone relinks nothing)
   add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/proc_host.py $<TARGET_FILE_DIR:${target}>
      VERBATIM)
   if(NOT TARGET proc_host_py)
      set(_host ${_PINMAME_PROC_LIST_DIR}/../src/proc/host/proc_host.py)
      add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/$<CONFIG>/proc_host.py
         COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_host} ${CMAKE_BINARY_DIR}/$<CONFIG>/proc_host.py
         DEPENDS ${_host}
         VERBATIM)
      add_custom_target(proc_host_py DEPENDS ${CMAKE_BINARY_DIR}/$<CONFIG>/proc_host.py)
   endif()
   add_dependencies(${target} proc_host_py)
   if(WIN32)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES ws2_32 iphlpapi)
      add_dependencies(${target} proc_ftd2xx)
      if(TARGET proc_ftd2xx_x86)
         add_dependencies(${target} proc_ftd2xx_x86)
      endif()
      if(TARGET proc_pinproc)
         add_dependencies(${target} proc_pinproc)
      endif()
      if(TARGET proc_elf_host)
         add_dependencies(${target} proc_elf_host)
      endif()
      if(TARGET proc_pinproc314)
         add_dependencies(${target} proc_pinproc314)
      endif()
      if(NOT PINMAME_SPOOKY)
         message(WARNING "PINMAME_PROC without PINMAME_SPOOKY: no spooky_host.exe, so a P-ROC game's Unity display does not start")
      endif()
   elseif(NOT APPLE)
      find_package(Threads REQUIRED)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES Threads::Threads ${CMAKE_DL_LIBS})
      if(TARGET proc_video)
         add_dependencies(${target} proc_video)
      endif()
      if(TARGET proc_native)
         add_dependencies(${target} proc_native)
      endif()
      if(TARGET proc_pinproc)
         add_dependencies(${target} proc_pinproc)
      endif()
      if(TARGET proc_pinproc314)
         add_dependencies(${target} proc_pinproc314)
      endif()
      if(NOT PINMAME_SPOOKY)
         message(WARNING "PINMAME_PROC without PINMAME_SPOOKY: no libspooky_host.so, so a P-ROC game's Unity display does not start")
      endif()
   endif()
   target_compile_definitions(${target} PRIVATE HAS_PROC=1)
endfunction()
