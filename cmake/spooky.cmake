# ---------------------------------------------------------------------------
#  Optional Spooky Pinball subsystem (src/spooky): Evil Dead
#
#  The game is a Unity program and runs as one, in a process of its own: vpmu_unity.exe, built here beside
#  the library. Windows x64 only so far; elsewhere the option does nothing. It needs nothing that is not in
#  the tree.
#
#  Usage in a top-level CMakeLists, after the target's own settings:
#      include(${CMAKE_SOURCE_DIR}/cmake/spooky.cmake)
#      pinmame_enable_spooky(<target>)
# ---------------------------------------------------------------------------

option(PINMAME_SPOOKY "Build the Spooky Pinball subsystem (src/spooky)" OFF)

set(_PINMAME_SPOOKY_DIR ${CMAKE_CURRENT_LIST_DIR}/..)

function(pinmame_enable_spooky target)
   if(NOT PINMAME_SPOOKY OR NOT PLATFORM MATCHES "^win(-mingw)?$" OR NOT ARCH STREQUAL "x64")
      return()
   endif()
   if(NOT TARGET spooky)
      # the runtime library the consumer uses
      if(MSVC)
         get_target_property(_rt ${target} MSVC_RUNTIME_LIBRARY)
         if(_rt)
            set(CMAKE_MSVC_RUNTIME_LIBRARY "${_rt}")
         endif()
      endif()
      add_library(spooky OBJECT
         ${_PINMAME_SPOOKY_DIR}/src/spooky/spooky_machine_win.cpp
         ${_PINMAME_SPOOKY_DIR}/src/spooky/spooky_pinmame.cpp
         ${_PINMAME_SPOOKY_DIR}/src/spooky/spooky_warden.cpp
      )
      set_target_properties(spooky PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
      add_executable(vpmu_unity WIN32
         ${_PINMAME_SPOOKY_DIR}/src/spooky/spooky_player.cpp
         ${_PINMAME_SPOOKY_DIR}/src/spooky/spooky_player_audio.cpp
      )
      set_target_properties(vpmu_unity PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
         RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:${target}>)
      target_link_libraries(vpmu_unity PRIVATE opengl32 gdi32 shell32 ole32 uuid)
      if(MSVC)
         target_compile_options(spooky PRIVATE /EHsc /W3)
         target_compile_options(vpmu_unity PRIVATE /EHsc /W3)
         target_compile_definitions(vpmu_unity PRIVATE _CRT_SECURE_NO_WARNINGS)
      else()
         target_link_options(vpmu_unity PRIVATE -municode -static)
      endif()
   endif()
   target_sources(${target} PRIVATE ${_PINMAME_SPOOKY_DIR}/src/wpc/spooky.c $<TARGET_OBJECTS:spooky>)
   target_compile_definitions(${target} PRIVATE HAS_SPOOKY=1)
   add_dependencies(${target} vpmu_unity)
endfunction()
