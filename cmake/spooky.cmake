# ---------------------------------------------------------------------------
#  Optional Spooky Pinball subsystem (src/spooky)
#
#  OFF by default. -DPINMAME_SPOOKY=ON registers src/wpc/spooky.c's games and
#  the Spooky CPU, and builds the game's host beside the PinMAME library: the
#  machine starts the game (Spooky's Unity program, as Spooky ships it) as a
#  child process. Windows: under spooky_host.exe, with Unity's Windows player.
#  Linux: Spooky's own Linux player, with libspooky_host.so preloaded; the
#  game on Godot on the official engine with vpmu_fast_gd.so. 64-bit; not
#  macOS yet.
#
#  The subsystem is its own OBJECT library (C++17), like Spike 2's.
#
#  Usage in a top-level CMakeLists:
#      include(${CMAKE_SOURCE_DIR}/cmake/spooky.cmake)
#      pinmame_enable_spooky(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_SPOOKY "Build the Spooky Pinball subsystem (src/spooky)" OFF)

set(_PINMAME_SPOOKY_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})
include(${CMAKE_CURRENT_LIST_DIR}/godot_extension.cmake)

set(_PINMAME_SPOOKY_SOURCES
   src/spooky/avr328p.cpp
   src/spooky/spooky_kit.cpp
   src/spooky/spooky_pinmame.cpp
   src/spooky/spooky_pinheck.cpp
   src/spooky/spooky_unpack.cpp
   src/spooky/spooky_warden.cpp
)

function(_pinmame_spooky_add_libraries reference_target)
   list(TRANSFORM _PINMAME_SPOOKY_SOURCES PREPEND ${_PINMAME_SPOOKY_LIST_DIR}/../)
   add_library(spooky OBJECT ${_PINMAME_SPOOKY_SOURCES})
   set_target_properties(spooky PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
   # zlib (the library's own copy): a set's zip may hold deflated files
   target_include_directories(spooky PRIVATE ${_PINMAME_SPOOKY_LIST_DIR}/../ext/zlib)
   if(MSVC)
      get_target_property(_rt ${reference_target} MSVC_RUNTIME_LIBRARY)
      if(_rt)
         set_target_properties(spooky PROPERTIES MSVC_RUNTIME_LIBRARY "${_rt}")
      endif()
      target_compile_options(spooky PRIVATE /EHsc /W3 /Zc:__cplusplus)
      target_compile_definitions(spooky PRIVATE _CRT_SECURE_NO_WARNINGS)
   endif()

   # the game's host: its own program, beside the library that starts it
   if(WIN32)
      add_executable(spooky_host WIN32 ${_PINMAME_SPOOKY_LIST_DIR}/../src/spooky/host/spooky_host.cpp)
      set_target_properties(spooky_host PROPERTIES
         CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
         RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      )
      if(MSVC)
         # no runtime to install beside it
         set_target_properties(spooky_host PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
         target_compile_options(spooky_host PRIVATE /EHsc /W4 /wd4100)
         target_compile_definitions(spooky_host PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
      endif()
      target_link_libraries(spooky_host PRIVATE ws2_32 user32)
      # the Godot game's (Looney Tunes): the SerialPort class its board opens through (cmake/godot_extension.cmake)
      pinmame_add_godot_extension()
   elseif(UNIX AND NOT APPLE)
      # Linux: preloaded under the game's own player, in the output folder beside the library (no versioned name)
      add_library(spooky_host SHARED ${_PINMAME_SPOOKY_LIST_DIR}/../src/spooky/host/spooky_host_linux.c
         ${_PINMAME_SPOOKY_LIST_DIR}/../src/spooky/host/godot_screen.c)
      set_target_properties(spooky_host PROPERTIES
         C_STANDARD 11 C_EXTENSIONS ON C_VISIBILITY_PRESET hidden
         LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      )
      # its functions stand in for libc's by name: no fortified forms of its own calls
      target_compile_options(spooky_host PRIVATE -Wall -Wextra -U_FORTIFY_SOURCE)
      find_package(Threads REQUIRED)
      target_link_libraries(spooky_host PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
      # the Godot game's (Looney Tunes), as on Windows: vpmu_fast_gd.so
      pinmame_add_godot_extension()
   endif()
endfunction()

function(pinmame_enable_spooky target)
   if(NOT PINMAME_SPOOKY)
      return()
   endif()
   if(NOT TARGET spooky)
      _pinmame_spooky_add_libraries(${target})
   endif()
   # src/wpc/spooky.c is PinMAME's half - machine driver, CPU interface, game data, I/O - built with
   # the consumer's own settings, wrapped in #if HAS_SPOOKY as src/wpc/driver.c and src/cpuintrf.c test as well
   target_sources(${target} PRIVATE
      ${_PINMAME_SPOOKY_LIST_DIR}/../src/wpc/spooky.c
      $<TARGET_OBJECTS:spooky>
   )
   if(WIN32)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES ws2_32)
      add_dependencies(${target} spooky_host vpmu_fast_gd)
   elseif(UNIX AND NOT APPLE)
      # dladdr (the library's own folder), shm_open (the game's frames)
      set_property(TARGET ${target} APPEND PROPERTY LINK_LIBRARIES ${CMAKE_DL_LIBS} rt)
      add_dependencies(${target} spooky_host vpmu_fast_gd)
   endif()
   target_compile_definitions(${target} PRIVATE HAS_SPOOKY=1)
endfunction()
