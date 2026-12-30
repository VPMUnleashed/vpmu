# ---------------------------------------------------------------------------
#  Optional FAST Pinball subsystem (src/fast)
#
#  OFF by default. -DPINMAME_FAST=ON registers src/wpc/fast.c's games (Barrels
#  of Fun's, on Godot) and builds the FAST board model into the PinMAME library:
#  a FAST Neuron controller (FP-CPU-2000) with its I/O loop, its driver rules and
#  its expansion boards (LEDs, servos), as FAST's own documents describe them
#  (src/fast/fast_board.h), and the game as a child process (fast_pinmame.cpp).
#  Windows: the official Godot of the game's version runs a Godot game, with our
#  GDExtension vpmu_fast_gd.dll (src/fast/gd), built here beside the library;
#  Linux: the same in bubblewrap (fast_linux.cpp), with vpmu_fast_gd.so and
#  under the library Spooky's players start under (libspooky_host.so,
#  cmake/spooky.cmake), which keeps the engine's window out of sight.
#  MPF of the game's version (a Python kept beside VPMU, mpf/<version>/) runs an
#  MPF game from its set's zip, with our launcher (src/fast/mpf), copied here
#  beside the library, and vpmu_mpf_zip.dll (the zip's files for MPF-MC's media
#  libraries), built here into mpf/.
#  The bench tools in src/fast/bench are built by src/fast/bench/build.cmd.
#
#  With -DPINMAME_PROC=ON too: the games whose maker's Linux programs run under
#  the ELF host (Pinball Brothers' Predator), started by P-ROC's game starter
#  (src/proc); without it they are left out.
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
   src/fast/lisy_board.cpp
   src/fast/fast_linux.cpp
   src/fast/fast_pinmame.cpp
)

function(_pinmame_fast_add_libraries reference_target)
   list(TRANSFORM _PINMAME_FAST_SOURCES PREPEND ${_PINMAME_FAST_LIST_DIR}/../)
   add_library(fast OBJECT ${_PINMAME_FAST_SOURCES})
   set_target_properties(fast PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
   if(PINMAME_PROC)
      target_compile_definitions(fast PRIVATE FAST_PROGRAMS=1)
   endif()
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
   if(WIN32)
      # an MPF game's launcher, mpf\vpmu_mpf.py, mpf\vpmu_set_zip.py and mpf\vpmu_fast_link\ (src/fast/mpf): beside
      # the library too; and vpmu_mpf_zip.dll, which MPF-MC's process loads (the set's zip for SDL and GStreamer)
      set(_mpf ${_PINMAME_FAST_LIST_DIR}/../src/fast/mpf)
      add_library(vpmu_mpf_zip SHARED ${_mpf}/vpmu_mpf_zip.cpp ${_mpf}/../../proc/host/host_sound.cpp)
      set_target_properties(vpmu_mpf_zip PROPERTIES
         CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON PREFIX ""
         RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>/mpf
      )
      if(MSVC)
         # no runtime to install beside it: it runs in the kit's Python
         set_target_properties(vpmu_mpf_zip PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
         target_compile_options(vpmu_mpf_zip PRIVATE /EHsc /W3)
         target_compile_definitions(vpmu_mpf_zip PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
      endif()
      add_custom_command(TARGET vpmu_mpf_zip POST_BUILD
         COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:vpmu_mpf_zip>/vpmu_fast_link
         COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_mpf}/vpmu_mpf.py ${_mpf}/vpmu_mpf_bundle.py ${_mpf}/vpmu_set_zip.py $<TARGET_FILE_DIR:vpmu_mpf_zip>/
         COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_mpf}/vpmu_fast_link/__init__.py ${_mpf}/vpmu_fast_link/protocol_vpmu.py
            $<TARGET_FILE_DIR:vpmu_mpf_zip>/vpmu_fast_link/
      )
   endif()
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
      add_dependencies(${target} vpmu_fast_gd vpmu_mpf_zip)
   elseif(UNIX AND NOT APPLE)
      # shm_open (the frame block) and dladdr (the library's folder)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES rt ${CMAKE_DL_LIBS})
      add_dependencies(${target} vpmu_fast_gd)
      if(TARGET spooky_host)
         add_dependencies(${target} spooky_host)
      endif()
   endif()
   target_compile_definitions(${target} PRIVATE HAS_FAST=1)
endfunction()
