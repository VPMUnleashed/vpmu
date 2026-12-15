# ---------------------------------------------------------------------------
#  Optional Stern Spike 2 subsystem (src/spike2)
#
#  OFF by default: it needs dynarmic (the ARMv7 recompiler, with its bundled
#  externals), which is not in the tree. Enable it with
#      -DPINMAME_SPIKE2=ON -DSPIKE2_DYNARMIC_DIR=<dynarmic>
#  which registers src/wpc/spike2.c's games and the Spike 2 CPU. The games need
#  a 64-bit build. The LCD is drawn with ANGLE, loaded when a game starts from
#  beside the PinMAME library (or the directory SPIKE2_ANGLE names); nothing of
#  it is linked. Its video clips' H.264 pictures come from the system's own
#  decoder (src/spike2/spike2_h264.h: Media Foundation on Windows, libavcodec
#  on Linux and macOS), loaded at run time as well: none is compiled in or linked.
#
#  Like Spike 1's (cmake/spike1.cmake) the subsystem is its own OBJECT library,
#  built with its own settings (C++20, RTTI). It shares Spike 1's filesystem
#  layer (src/spike1/spike1_vfs.cpp): from the Spike 1 library when that is
#  built too, else compiled here.
#
#  Usage in a top-level CMakeLists: after pinmame_enable_spike1(), do
#      include(${CMAKE_SOURCE_DIR}/cmake/spike2.cmake)
#      pinmame_enable_spike2(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_SPIKE2 "Build the Stern Spike 2 subsystem (src/spike2)" OFF)

set(_PINMAME_SPIKE2_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})
include(${CMAKE_CURRENT_LIST_DIR}/spike2_dynarmic.cmake)
set(SPIKE2_DYNARMIC_DIR "${_PINMAME_SPIKE2_LIST_DIR}/../ext/dynarmic" CACHE PATH "dynarmic checkout, with its externals")

set(_PINMAME_SPIKE2_SOURCES
   src/spike2/spike2_cpu.cpp
   src/spike2/spike2_crypto.cpp
   src/spike2/spike2_devices.cpp
   src/spike2/spike2_h264.cpp
   src/spike2/spike2_hle.cpp
   src/spike2/spike2_hle_gl.cpp
   src/spike2/spike2_hle_gst.cpp
   src/spike2/spike2_hle_libs.cpp
   src/spike2/spike2_linux.cpp
   src/spike2/spike2_memory.cpp
   src/spike2/spike2_pinmame.cpp
   src/spike2/spike2_set.cpp
   src/spike2/spike2_video.cpp
)

function(_pinmame_spike2_add_libraries reference_target)
   # the runtime library the consumer uses, for every library linked into it
   if(MSVC)
      get_target_property(_rt ${reference_target} MSVC_RUNTIME_LIBRARY)
      if(_rt)
         set(CMAKE_MSVC_RUNTIME_LIBRARY "${_rt}")
      endif()
   endif()

   # dynarmic: both frontends, its bundled externals, no tests. SPIKE 2 uses A32 alone; the one dynarmic is
   # shared with src/cgc (cmake/cgc.cmake adds none of its own once this one exists), whose Tales of the
   # Arabian Nights is an A64 program
   set(DYNARMIC_FRONTENDS "A32;A64" CACHE STRING "" FORCE)
   set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
   set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
   set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
   set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
   # without the consumer's directory-wide definitions: PinMAME.exe's NONAMELESSUNION (for DirectX)
   # renames the Windows unwind structure's fields dynarmic's exception handler uses
   get_directory_property(_defs COMPILE_DEFINITIONS)
   set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "")
   spike2_dynarmic_patches(${SPIKE2_DYNARMIC_DIR})
   add_subdirectory(${SPIKE2_DYNARMIC_DIR} ${CMAKE_BINARY_DIR}/spike2_dynarmic EXCLUDE_FROM_ALL)
   set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "${_defs}")
   # xbyak's cache topology (unused here) needs a Windows 11 SDK's CACHE_RELATIONSHIP
   target_compile_definitions(dynarmic PRIVATE XBYAK_CPU_CACHE=0)

   set(_srcs "")
   foreach(_s IN LISTS _PINMAME_SPIKE2_SOURCES)
      list(APPEND _srcs ${_PINMAME_SPIKE2_LIST_DIR}/../${_s})
   endforeach()
   add_library(spike2 OBJECT ${_srcs})
   target_include_directories(spike2 BEFORE PRIVATE ${_PINMAME_SPIKE2_LIST_DIR}/../src/spike2 ${_PINMAME_SPIKE2_LIST_DIR}/../src/spike1)
   target_link_libraries(spike2 PRIVATE dynarmic)
   set_target_properties(spike2 PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED ON
      POSITION_INDEPENDENT_CODE ON
   )
   if(MSVC)
      target_compile_options(spike2 PRIVATE /GR /EHsc /W3 /bigobj /Zc:__cplusplus)
   else()
      target_compile_options(spike2 PRIVATE -frtti -fno-strict-aliasing -w)
   endif()

   # Spike 1's filesystem layer, when no Spike 1 library carries it; C++17 code
   if(NOT TARGET spike1)
      add_library(spike2_vfs OBJECT ${_PINMAME_SPIKE2_LIST_DIR}/../src/spike1/spike1_vfs.cpp)
      set_target_properties(spike2_vfs PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
   endif()
endfunction()

# Attach the Spike 2 subsystem to a pinmame target. No-op unless PINMAME_SPIKE2 is ON.
function(pinmame_enable_spike2 target)
   if(NOT PINMAME_SPIKE2)
      return()
   endif()
   if(NOT TARGET spike2)
      _pinmame_spike2_add_libraries(${target})
   endif()
   # src/wpc/spike2.c is PinMAME's half - machine driver, CPU interface, game data, I/O, the LCD,
   # sound, NVRAM - built with the consumer's own settings, wrapped in #if HAS_SPIKE2 as
   # src/wpc/driver.c and src/cpuintrf.c test as well
   target_sources(${target} PRIVATE
      ${_PINMAME_SPIKE2_LIST_DIR}/../src/wpc/spike2.c
      $<TARGET_OBJECTS:spike2>
   )
   if(TARGET spike2_vfs)
      target_sources(${target} PRIVATE $<TARGET_OBJECTS:spike2_vfs>)
   endif()
   # as a property: the consumer may link with target_link_libraries' plain signature (PinMAME.exe's
   # CMakeLists does) or the keyword one (libpinmame's), and the two cannot be mixed on one target
   set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES dynarmic)
   # the system's H.264 decoder (src/spike2/spike2_h264.cpp), found at run time: COM's
   # CoCreateInstance on Windows (Media Foundation itself is loaded then), dlopen on Linux and macOS
   if(WIN32)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES ole32)
   elseif(CMAKE_DL_LIBS)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES ${CMAKE_DL_LIBS})
   endif()
   target_compile_definitions(${target} PRIVATE HAS_SPIKE2=1)
endfunction()
