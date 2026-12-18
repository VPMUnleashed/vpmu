# VPMU's VPX plugin: VPX's PinMAME plugin (this folder, see UPSTREAM.md) under the id VPMU (VPMUnleashed),
# loading the library of our own systems only (PINMAME_VPMU), vpmu64.dll. Added by
# cmake/libpinmame/CMakeLists.txt; it installs as a VPX plugin folder:
#    plugin.cfg, plugin-vpmu64.dll, vpmu64.dll (+ ANGLE beside it for Spike 2's LCD) on Windows,
#    plugin.cfg, plugin-vpmu.so, libvpmu.so on Linux, x64 or aarch64 (the system's EGL/GLES for Spike 2's LCD),
#    plugin.cfg, plugin-vpmu.dylib, libvpmu.dylib on macOS, arm64 or x64 (+ ANGLE beside it for Spike 2's LCD)

# the plugin's own settings, as VPX builds it (make/CMakeLists_plugin_PinMAME.txt), not PinMAME's
# directory-wide definitions and options
set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "" COMPILE_OPTIONS "")

file(GLOB _vpmu_plugin_sources ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.h)
add_library(vpmu_plugin MODULE ${_vpmu_plugin_sources})

# the plugin includes "pinmame/libpinmame.h" and "pinmame/PinMAMEPlugin.h": this tree's own
set(_vpmu_inc ${CMAKE_CURRENT_BINARY_DIR}/include)
configure_file(${CMAKE_SOURCE_DIR}/src/libpinmame/libpinmame.h ${_vpmu_inc}/pinmame/libpinmame.h COPYONLY)
configure_file(${CMAKE_SOURCE_DIR}/src/libpinmame/PinMAMEPlugin.h ${_vpmu_inc}/pinmame/PinMAMEPlugin.h COPYONLY)
target_include_directories(vpmu_plugin PRIVATE
   ${CMAKE_CURRENT_SOURCE_DIR}
   ${CMAKE_CURRENT_SOURCE_DIR}/third-party
   ${_vpmu_inc}
   ${CMAKE_SOURCE_DIR}/ext
)

# linked by file, so none of the library's own include directories (src/, with a common.h) come along
add_dependencies(vpmu_plugin pinmame_shared)
target_link_libraries(vpmu_plugin PRIVATE $<TARGET_LINKER_FILE:pinmame_shared>)

set_target_properties(vpmu_plugin PROPERTIES
   PREFIX ""
   CXX_STANDARD 20
   CXX_STANDARD_REQUIRED ON
   RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
   LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>
)
if(MSVC)
   set_target_properties(vpmu_plugin PROPERTIES
      OUTPUT_NAME plugin-vpmu64
      MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
   )
   target_compile_options(vpmu_plugin PRIVATE /GR /EHsc /Zc:__cplusplus /w44005
      $<$<CONFIG:Release>:/O2 /Oi /fp:fast /fp:except- /GF /GS- /Gy /GL>)
   target_link_options(vpmu_plugin PRIVATE $<$<CONFIG:Release>:/INCREMENTAL:NO /OPT:REF /OPT:ICF /LTCG>)
elseif(MINGW)
   set_target_properties(vpmu_plugin PROPERTIES OUTPUT_NAME plugin-vpmu64)
elseif(APPLE)
   # macOS, named as VPX names its own PinMAME plugin there (plugin-pinmame.dylib, a module with that suffix);
   # libvpmu.dylib is found beside the plugin (@loader_path)
   set_target_properties(vpmu_plugin PROPERTIES
      OUTPUT_NAME plugin-vpmu
      SUFFIX ".dylib"
      BUILD_RPATH "@loader_path"
      INSTALL_RPATH "@loader_path"
   )
   target_compile_definitions(vpmu_plugin PRIVATE "__forceinline=__attribute__((always_inline)) inline")
else()
   # Linux, named as VPX names its own PinMAME plugin there (plugin-pinmame.so); libvpmu.so is found beside the
   # plugin ($ORIGIN)
   set_target_properties(vpmu_plugin PROPERTIES
      OUTPUT_NAME plugin-vpmu
      BUILD_RPATH "$ORIGIN"
      INSTALL_RPATH "$ORIGIN"
   )
   target_compile_definitions(vpmu_plugin PRIVATE "__forceinline=__attribute__((always_inline)) inline")
   target_link_libraries(vpmu_plugin PRIVATE ${CMAKE_DL_LIBS})  # dladdr (GetPluginPath), in libdl before glibc 2.34
endif()
add_custom_command(TARGET vpmu_plugin POST_BUILD
   COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/plugin.cfg $<TARGET_FILE_DIR:vpmu_plugin>/plugin.cfg)
