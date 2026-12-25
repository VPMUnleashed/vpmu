# ---------------------------------------------------------------------------
#  Optional FAST Pinball subsystem (src/fast)
#
#  OFF by default. -DPINMAME_FAST=ON registers src/wpc/fast.c's games (Barrels
#  of Fun's, on Godot) and builds the FAST board model into the PinMAME library:
#  a FAST Neuron controller (FP-CPU-2000) with its I/O loop, its driver rules and
#  its expansion boards (LEDs, servos), as FAST's own documents describe them
#  (src/fast/fast_board.h), and the game as a child process (fast_pinmame.cpp).
#  Windows: the official Godot of the game's version runs it, with our
#  GDExtension vpmu_fast_gd.dll (src/fast/gd), built here beside the library.
#  The bench tools in src/fast/bench are built by src/fast/bench/build.cmd.
#
#  The subsystem is its own OBJECT library (C++17), like Spooky's.
#
#  Usage in a top-level CMakeLists:
#      include(${CMAKE_SOURCE_DIR}/cmake/fast.cmake)
#      pinmame_enable_fast(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_FAST "Build the FAST Pinball subsystem (src/fast)" OFF)

set(_PINMAME_FAST_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})
include(${CMAKE_CURRENT_LIST_DIR}/godot_extension.cmake)

set(_PINMAME_FAST_SOURCES
   src/fast/fast_board.cpp
   src/fast/fast_pinmame.cpp
)

function(_pinmame_fast_add_libraries reference_target)
   list(TRANSFORM _PINMAME_FAST_SOURCES PREPEND ${_PINMAME_FAST_LIST_DIR}/../)
   add_library(fast OBJECT ${_PINMAME_FAST_SOURCES})
   set_target_properties(fast PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
   if(MSVC)
      get_target_property(_rt ${reference_target} MSVC_RUNTIME_LIBRARY)
      if(_rt)
         set_target_properties(fast PROPERTIES MSVC_RUNTIME_LIBRARY "${_rt}")
      endif()
      target_compile_options(fast PRIVATE /EHsc /W4 /wd4100 /Zc:__cplusplus)
      target_compile_definitions(fast PRIVATE _CRT_SECURE_NO_WARNINGS)
   else()
      target_compile_options(fast PRIVATE -Wall -Wextra)
   endif()

   # the game's SerialPort: a GDExtension the official engine loads, beside the library that starts the game
   pinmame_add_godot_extension()
endfunction()

function(pinmame_enable_fast target)
   if(NOT PINMAME_FAST)
      return()
   endif()
   if(NOT TARGET fast)
      _pinmame_fast_add_libraries(${target})
   endif()
   # src/wpc/fast.c is PinMAME's half - machine driver, CPU interface, game data, I/O - built with the
   # consumer's own settings, wrapped in #if HAS_FAST as src/wpc/driver.c and src/cpuintrf.c test as well
   target_sources(${target} PRIVATE
      ${_PINMAME_FAST_LIST_DIR}/../src/wpc/fast.c
      $<TARGET_OBJECTS:fast>
   )
   if(WIN32)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES ws2_32)
      add_dependencies(${target} vpmu_fast_gd)
   elseif(UNIX AND NOT APPLE)
      # shm_open (the frame block's code, which Linux does not run yet)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES rt)
   endif()
   target_compile_definitions(${target} PRIVATE HAS_FAST=1)
endfunction()
