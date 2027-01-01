# ---------------------------------------------------------------------------
#  Optional Chicago Gaming subsystem (src/cgc)
#
#  OFF by default: it needs dynarmic (the ARM recompiler, with its bundled
#  externals), which is not in the tree. Enable it with
#      -DPINMAME_CGC=ON -DCGC_DYNARMIC_DIR=<dynarmic>
#  which registers src/wpc/cgcpf.c's, cgccc.c's, cgcwpc.c's, cgcfh2.c's, cgcww.c's and cgctotan.c's
#  games (Pulp Fiction, Cactus Canyon, the WPC remakes, FunHouse 2.0, Whirlwind: Total Chaos, Tales of
#  the Arabian Nights)
#  and the Chicago Gaming CPU. The game needs a 64-bit build: the guest's 4 GB address space is
#  reserved in the host's.
#
#  The subsystem is its own OBJECT library, built with its own settings (C++20,
#  RTTI) that the rest of PinMAME must not have.
#
#  Usage in a top-level CMakeLists: last, after the target's own
#  target_compile_options() and set_target_properties(), do
#      include(${CMAKE_SOURCE_DIR}/cmake/cgc.cmake)
#      pinmame_enable_cgc(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_CGC "Build the Chicago Gaming subsystem (src/cgc)" OFF)

set(_PINMAME_CGC_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})
include(${_PINMAME_CGC_LIST_DIR}/vpmu_common.cmake)   # vpmu_common_attach()
set(CGC_DYNARMIC_DIR "${_PINMAME_CGC_LIST_DIR}/../ext/dynarmic" CACHE PATH "dynarmic checkout, with its externals")

set(_PINMAME_CGC_SOURCES
   src/cgc/cgc_a64_cpu.cpp
   src/cgc/cgc_a64_drm.cpp
   src/cgc/cgc_a64_hle.cpp
   src/cgc/cgc_a64_linux.cpp
   src/cgc/cgc_a64_memory.cpp
   src/cgc/cgc_a64_sdl.cpp
   src/cgc/cgc_cc.cpp
   src/cgc/cgc_cpu.cpp
   src/cgc/cgc_devices.cpp
   src/cgc/cgc_fh2.cpp
   src/cgc/cgc_fh2_ogg.c
   src/cgc/cgc_fh2_sound.cpp
   src/cgc/cgc_fh2_video.cpp
   src/cgc/cgc_hle.cpp
   src/cgc/cgc_linux.cpp
   src/cgc/cgc_m6808.cpp
   src/cgc/cgc_m6809.cpp
   src/cgc/cgc_memory.cpp
   src/cgc/cgc_pinmame.cpp
   src/cgc/cgc_pinsound.cpp
   src/cgc/cgc_s11b.cpp
   src/cgc/cgc_s11cs.cpp
   src/cgc/cgc_set.cpp
   src/cgc/cgc_totan.cpp
   src/cgc/cgc_vfs.cpp
   src/cgc/cgc_wpc.cpp
   src/cgc/cgc_wpc89.cpp
)

function(_pinmame_cgc_add_libraries reference_target)
   # the runtime library the consumer uses, for every library linked into it
   if(MSVC)
      get_target_property(_rt ${reference_target} MSVC_RUNTIME_LIBRARY)
      if(_rt)
         set(CMAKE_MSVC_RUNTIME_LIBRARY "${_rt}")
      endif()
   endif()

   # dynarmic: both frontends (A32 for the 32-bit games, A64 for Tales of the Arabian Nights), its
   # bundled externals, no tests
   set(DYNARMIC_FRONTENDS "A32;A64" CACHE STRING "" FORCE)
   set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
   set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
   set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
   set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
   # without the consumer's directory-wide definitions: PinMAME.exe's NONAMELESSUNION (for DirectX)
   # renames the Windows unwind structure's fields dynarmic's exception handler uses
   get_directory_property(_defs COMPILE_DEFINITIONS)
   set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "")
   if(NOT TARGET dynarmic)
      add_subdirectory(${CGC_DYNARMIC_DIR} ${CMAKE_BINARY_DIR}/cgc_dynarmic EXCLUDE_FROM_ALL)
      # xbyak's cache topology (unused here) needs a Windows 11 SDK's CACHE_RELATIONSHIP
      target_compile_definitions(dynarmic PRIVATE XBYAK_CPU_CACHE=0)
   endif()
   set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "${_defs}")

   set(_srcs "")
   foreach(_s IN LISTS _PINMAME_CGC_SOURCES)
      list(APPEND _srcs ${_PINMAME_CGC_LIST_DIR}/../${_s})
   endforeach()
   add_library(cgc OBJECT ${_srcs})
   # zlib (cgc_pinmame.cpp, cgc_pf_program.h): its sources are the consumer's own (ext/zlib)
   # and stb_vorbis (ext/miniaudio/extras), its sound packs' Ogg (cgc_fh2_ogg.c)
   target_include_directories(cgc BEFORE PRIVATE ${_PINMAME_CGC_LIST_DIR}/../src/cgc ${_PINMAME_CGC_LIST_DIR}/../ext/zlib ${_PINMAME_CGC_LIST_DIR}/../ext)
   target_link_libraries(cgc PRIVATE dynarmic)
   set_target_properties(cgc PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED ON
      POSITION_INDEPENDENT_CODE ON
   )
   if(MSVC)
      target_compile_options(cgc PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
      # std::filesystem::u8path, which the subsystem uses for C++17 and C++20 alike
      target_compile_definitions(cgc PRIVATE _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
   else()
      target_compile_options(cgc PRIVATE -frtti -fno-strict-aliasing -w)
   endif()
endfunction()

# Attach the Chicago Gaming subsystem to a pinmame target. No-op unless PINMAME_CGC is ON.
function(pinmame_enable_cgc target)
   if(NOT PINMAME_CGC)
      return()
   endif()
   if(NOT TARGET cgc)
      _pinmame_cgc_add_libraries(${target})
   endif()
   # src/wpc/cgcpf.c is PinMAME's half - machine driver, CPU interface, game data, I/O, sound,
   # NVRAM - built with the consumer's own settings, wrapped in #if HAS_CGC as src/wpc/driver.c
   # and src/cpuintrf.c test as well
   target_sources(${target} PRIVATE
      ${_PINMAME_CGC_LIST_DIR}/../src/wpc/cgc.c
      ${_PINMAME_CGC_LIST_DIR}/../src/wpc/cgcpf.c
      ${_PINMAME_CGC_LIST_DIR}/../src/wpc/cgccc.c
      ${_PINMAME_CGC_LIST_DIR}/../src/wpc/cgcwpc.c
      ${_PINMAME_CGC_LIST_DIR}/../src/wpc/cgcfh2.c
      ${_PINMAME_CGC_LIST_DIR}/../src/wpc/cgcww.c
      ${_PINMAME_CGC_LIST_DIR}/../src/wpc/cgctotan.c
      $<TARGET_OBJECTS:cgc>
   )
   vpmu_common_attach(${target})   # FunHouse 2.0's pictures (src/cgc/cgc_fh2_video.cpp)
   # as a property: the consumer may link with target_link_libraries' plain signature (PinMAME.exe's
   # CMakeLists does) or the keyword one (libpinmame's), and the two cannot be mixed on one target
   set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES dynarmic)
   target_compile_definitions(${target} PRIVATE HAS_CGC=1)
endfunction()
