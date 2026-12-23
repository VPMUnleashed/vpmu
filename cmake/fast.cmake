# ---------------------------------------------------------------------------
#  Optional FAST Pinball subsystem (src/fast)
#
#  OFF by default. -DPINMAME_FAST=ON builds the FAST board model into the
#  PinMAME library: a FAST Neuron controller (FP-CPU-2000) with its I/O loop,
#  its driver rules and its expansion boards (LEDs, servos), as FAST's own
#  documents describe them (src/fast/fast_board.h). The games on FAST boards
#  (Barrels of Fun's, on Godot) and the way each runs beside PinMAME come with
#  their machine driver; the bench tools in src/fast/bench and src/fast/gd are
#  built by src/fast/bench/build.cmd, not here.
#
#  The subsystem is its own OBJECT library (C++17), like Spooky's.
#
#  Usage in a top-level CMakeLists:
#      include(${CMAKE_SOURCE_DIR}/cmake/fast.cmake)
#      pinmame_enable_fast(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_FAST "Build the FAST Pinball subsystem (src/fast)" OFF)

set(_PINMAME_FAST_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})

set(_PINMAME_FAST_SOURCES
   src/fast/fast_board.cpp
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
endfunction()

function(pinmame_enable_fast target)
   if(NOT PINMAME_FAST)
      return()
   endif()
   if(NOT TARGET fast)
      _pinmame_fast_add_libraries(${target})
   endif()
   target_sources(${target} PRIVATE $<TARGET_OBJECTS:fast>)
   target_compile_definitions(${target} PRIVATE HAS_FAST=1)
endfunction()
