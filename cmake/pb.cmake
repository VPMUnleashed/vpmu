# ---------------------------------------------------------------------------
#  Optional Pinball Brothers subsystem (src/pb)
#
#  OFF by default. -DPINMAME_PB=ON registers src/wpc/pb.c's games (Alien) and the Pinball Brothers CPU, and builds
#  the Pinball Brothers boards' model (src/pb/pb_board.cpp: the I/O boards behind the two USB serial lines the
#  game's pinprog opens; pb_heighway.cpp: those of its first maker, Heighway Pinball, on four) and its connection to the machine and to the game (src/pb/pb_pinmame.cpp, pb_public.h)
#  into the PinMAME library. The game's programs are Linux programs of the maker's, run under the ELF host on
#  Windows and natively on Linux (x86-64, inside bubblewrap, with libproc_native.so), started by P-ROC's game
#  starter: so -DPINMAME_PB=ON needs -DPINMAME_PROC=ON (src/proc), which
#  carries each serial line to the boards as a link (VPMU_ELF_SERIAL).
#  On Windows, beside the library: pb_board_test and pb_heighway_test (the models' tests; its exit code is the failures) and pb_stand
#  (the model behind two links, standing in for a machine's boards when the game runs without PinMAME).
#
#  The model and the rest are OBJECT libraries of their own (C++17), like Spooky's and P-ROC's.
#
#  Usage in a top-level CMakeLists:
#      include(${CMAKE_SOURCE_DIR}/cmake/pb.cmake)
#      pinmame_enable_pb(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_PB "Build the Pinball Brothers subsystem (src/pb)" OFF)

set(_PINMAME_PB_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})

function(_pinmame_pb_cxx target reference_target)
   set_target_properties(${target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
   if(MSVC)
      get_target_property(_rt ${reference_target} MSVC_RUNTIME_LIBRARY)
      if(_rt)
         set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "${_rt}")
      endif()
      target_compile_options(${target} PRIVATE /EHsc /W4 /Zc:__cplusplus /utf-8)
      target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
   endif()
endfunction()

function(_pinmame_pb_add_libraries reference_target)
   set(_pb ${_PINMAME_PB_LIST_DIR}/../src/pb)
   # the model alone (no I/O, no clock), which the tools build on too
   add_library(pb_board OBJECT ${_pb}/pb_board.cpp ${_pb}/pb_heighway.cpp)
   _pinmame_pb_cxx(pb_board ${reference_target})
   # its connection to the machine (pb_public.h) and the game, on P-ROC's link and game starter
   add_library(pb OBJECT ${_pb}/pb_pinmame.cpp)
   _pinmame_pb_cxx(pb ${reference_target})

   if(WIN32)
      add_executable(pb_board_test ${_pb}/tools/pb_board_test.cpp $<TARGET_OBJECTS:pb_board>)
      add_executable(pb_stand ${_pb}/tools/pb_stand.cpp ${_PINMAME_PB_LIST_DIR}/../src/proc/proc_link.cpp $<TARGET_OBJECTS:pb_board>)
      target_link_libraries(pb_stand PRIVATE ws2_32)
      add_executable(pb_heighway_test ${_pb}/tools/pb_heighway_test.cpp $<TARGET_OBJECTS:pb_board>)
      foreach(_t pb_board_test pb_heighway_test pb_stand)
         _pinmame_pb_cxx(${_t} ${reference_target})
         set_target_properties(${_t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)
      endforeach()
   endif()
endfunction()

function(pinmame_enable_pb target)
   if(NOT PINMAME_PB)
      return()
   endif()
   if(NOT PINMAME_PROC)
      message(FATAL_ERROR "PINMAME_PB needs PINMAME_PROC: Pinball Brothers' games run under P-ROC's ELF host (elf_host.exe), started by its game starter")
   endif()
   if(NOT TARGET pb)
      _pinmame_pb_add_libraries(${target})
   endif()
   # src/wpc/pb.c is PinMAME's half - machine driver, CPU interface, game data, I/O - built with the consumer's own
   # settings, wrapped in #if HAS_PB as src/wpc/driver.c and src/cpuintrf.c test as well
   target_sources(${target} PRIVATE
      ${_PINMAME_PB_LIST_DIR}/../src/wpc/pb.c
      $<TARGET_OBJECTS:pb_board>
      $<TARGET_OBJECTS:pb>
   )
   target_compile_definitions(${target} PRIVATE HAS_PB=1)
endfunction()
