# ---------------------------------------------------------------------------
#  The GDExtension vpmu_fast_gd.dll (src/fast/gd): the SerialPort class that a
#  Godot game on the official engine opens its board with. FAST's games use it
#  (cmake/fast.cmake), and Spooky's Godot game (Looney Tunes, cmake/spooky.cmake):
#  it is made once, beside the library, for whichever of the two is built.
#  Windows: vpmu_fast_gd.dll. Linux: vpmu_fast_gd.so (FAST's games alone).
# ---------------------------------------------------------------------------

set(_PINMAME_GODOT_EXTENSION_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})

function(pinmame_add_godot_extension)
   if(APPLE OR NOT (WIN32 OR UNIX) OR TARGET vpmu_fast_gd)
      return()
   endif()
   set(_src ${_PINMAME_GODOT_EXTENSION_LIST_DIR}/../src/fast/gd)
   add_library(vpmu_fast_gd SHARED ${_src}/fast_serial_gd.cpp)
   set_target_properties(vpmu_fast_gd PROPERTIES
      CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON PREFIX ""
      RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
      LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
   )
   target_include_directories(vpmu_fast_gd PRIVATE ${_src}/godot)
   if(MSVC)
      # no runtime to install beside it: it runs in the engine's process
      set_target_properties(vpmu_fast_gd PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
      target_compile_options(vpmu_fast_gd PRIVATE /EHsc /W3)
      target_compile_definitions(vpmu_fast_gd PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
   endif()
   if(WIN32)
      target_link_libraries(vpmu_fast_gd PRIVATE ws2_32 user32)
   else()
      # one function is seen from outside, and the C++ runtime is its own: Godot's engine brings none for it
      set_target_properties(vpmu_fast_gd PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
      target_compile_options(vpmu_fast_gd PRIVATE -Wall -Wextra)
      target_link_options(vpmu_fast_gd PRIVATE -static-libstdc++ -static-libgcc -Wl,--no-undefined)
      find_package(Threads REQUIRED)
      target_link_libraries(vpmu_fast_gd PRIVATE rt Threads::Threads)
   endif()
endfunction()
