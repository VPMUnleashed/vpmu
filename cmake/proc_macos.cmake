# Experimental macOS ARM64 Python 3.14 P-ROC module. This builds only the
# native Python/board bridge; it does not enable game startup or ROM building.
include(FetchContent)
set(PINMAME_PROC_MACOS_VPX_FRAMEWORKS "" CACHE PATH "VPX Frameworks folder for testing its FFmpeg runtime")
option(PINMAME_PROC_MACOS_FFMPEG_EXPERIMENT "Enable the experimental FFmpeg decoder in the local macOS P-ROC build" OFF)
option(PINMAME_PROC_MACOS_GAME_EXPERIMENT "Enable the local experimental Galactic Tank Force macOS starter" OFF)

function(pinmame_add_macos_pinproc314)
   find_package(Python3 3.14 EXACT COMPONENTS Interpreter Development.Module REQUIRED)

   # Same upstream revisions and hashes as the Windows and Linux builds.
   FetchContent_Declare(libpinproc
      URL https://github.com/preble/libpinproc/archive/bd0046c14467802722f4a64637c75b1584a07876.tar.gz
      URL_HASH SHA256=e70b12bbaadde4aafbe3c9cc1a871571e3a6f5b9f9580c9cd3404d64eff9bf24
      DOWNLOAD_EXTRACT_TIMESTAMP ON
      SOURCE_SUBDIR _not_built_by_cmake)
   FetchContent_Declare(pypinproc
      URL https://github.com/preble/pypinproc/archive/9f6c0d7ecc97cf217c304eb54f65aa2686e4386f.tar.gz
      URL_HASH SHA256=413f16450f15adc6515ebf2ca3734449edf7d92c0f073ea372a5caf8730e7947
      DOWNLOAD_EXTRACT_TIMESTAMP ON
      SOURCE_SUBDIR _not_built_by_cmake)
   FetchContent_MakeAvailable(libpinproc pypinproc)
   set(_src ${_PINMAME_PROC_LIST_DIR}/../src)
   set(_lp ${libpinproc_SOURCE_DIR})
   set(_pp ${pypinproc_SOURCE_DIR})
   set(_pp3 ${CMAKE_BINARY_DIR}/_deps/pinproc3-macos)
   file(MAKE_DIRECTORY ${_pp3})

   # Apply the same Python 3 source adaptations as the existing Windows build,
   # but only to generated copies in the build directory.
   foreach(_f pypinproc.cpp dmdutil.cpp)
      file(READ ${_pp}/${_f} _c)
      string(REGEX MATCHALL "PyObject_HEAD_INIT\\(NULL\\)[ \t\r\n]*0," _heads "${_c}")
      string(REGEX MATCHALL "self->ob_type->tp_free" _types "${_c}")
      list(LENGTH _heads _nh)
      list(LENGTH _types _nt)
      if(NOT _nh EQUAL 1 OR NOT _nt EQUAL 1)
         message(FATAL_ERROR "Unexpected pypinproc source in ${_f}: check Python 3 adaptations")
      endif()
      string(REGEX REPLACE "PyObject_HEAD_INIT\\(NULL\\)[ \t\r\n]*0," "PyVarObject_HEAD_INIT(NULL, 0)" _c "${_c}")
      string(REPLACE "self->ob_type->tp_free" "Py_TYPE(self)->tp_free" _c "${_c}")
      if(EXISTS ${_pp3}/${_f})
         file(READ ${_pp3}/${_f} _old)
      else()
         set(_old "")
      endif()
      if(NOT _old STREQUAL _c)
         file(WRITE ${_pp3}/${_f} "${_c}")
      endif()
   endforeach()

   add_library(proc_ftdi_macos STATIC ${_src}/proc/ftdi/ftdi_vpmu.cpp)
   target_include_directories(proc_ftdi_macos PUBLIC ${_src}/proc/ftdi)
   set_target_properties(proc_ftdi_macos PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)

   add_library(proc_libpinproc_macos STATIC ${_lp}/src/pinproc.cpp ${_lp}/src/PRDevice.cpp ${_lp}/src/PRHardware.cpp)
   target_include_directories(proc_libpinproc_macos PUBLIC ${_lp}/include)
   target_link_libraries(proc_libpinproc_macos PRIVATE proc_ftdi_macos)
   target_compile_options(proc_libpinproc_macos PRIVATE -Wno-write-strings -Wno-unused-result)
   set_target_properties(proc_libpinproc_macos PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)

   Python3_add_library(proc_pinproc314_macos MODULE WITH_SOABI
      ${_pp3}/pypinproc.cpp ${_pp3}/dmdutil.cpp ${_pp}/dmd.c ${_src}/proc/pinproc3/pinproc3.cpp)
   target_include_directories(proc_pinproc314_macos PRIVATE ${_src}/proc/pinproc3 ${_pp})
   target_link_libraries(proc_pinproc314_macos PRIVATE proc_libpinproc_macos proc_ftdi_macos)
   target_compile_options(proc_pinproc314_macos PRIVATE
      $<$<COMPILE_LANGUAGE:CXX>:-include> $<$<COMPILE_LANGUAGE:CXX>:${_src}/proc/pinproc3/pinproc3.h>
      -Wno-write-strings -Wno-unused-result -fno-strict-aliasing)
   set_target_properties(proc_pinproc314_macos PROPERTIES
      OUTPUT_NAME pinproc CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON
      C_VISIBILITY_PRESET default CXX_VISIBILITY_PRESET default
      LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)

   # A synthetic P3-ROC board: no game software, hardware, or VPX settings.
   add_executable(proc_board_macos_test
      ${_src}/proc/tests/macos_board_harness.cpp
      ${_src}/proc/proc_board.cpp ${_src}/proc/proc_link.cpp)
   target_include_directories(proc_board_macos_test PRIVATE ${_src}/proc)
   set_target_properties(proc_board_macos_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
   add_custom_target(check_pinproc314_macos
      COMMAND ${Python3_EXECUTABLE} ${_src}/proc/tests/test_pinproc_macos.py
         $<TARGET_FILE_DIR:proc_pinproc314_macos> $<TARGET_FILE:proc_board_macos_test>
      DEPENDS proc_pinproc314_macos proc_board_macos_test
      USES_TERMINAL VERBATIM)

   # This test additionally needs PyYAML and oscpy; allow a separate virtualenv
   # without changing which Python headers are used to build the module.
   set(_test_python ${Python3_EXECUTABLE})
   if(PINMAME_PROC_MACOS_TEST_PYTHON)
      set(_test_python ${PINMAME_PROC_MACOS_TEST_PYTHON})
   endif()
   add_custom_target(check_proc_host_macos
      COMMAND ${_test_python} ${_src}/proc/tests/test_proc_host_macos.py
         ${_src}/proc/host/proc_host.py $<TARGET_FILE_DIR:proc_pinproc314_macos> $<TARGET_FILE:proc_board_macos_test>
      DEPENDS proc_pinproc314_macos proc_board_macos_test
      USES_TERMINAL VERBATIM)
   add_custom_target(check_proc_host_sandbox_macos
      COMMAND ${CMAKE_COMMAND} -E env VPMU_PROC_SANDBOX_TEST=1
         ${_test_python} ${_src}/proc/tests/test_proc_host_macos.py
         ${_src}/proc/host/proc_host.py $<TARGET_FILE_DIR:proc_pinproc314_macos> $<TARGET_FILE:proc_board_macos_test>
      DEPENDS proc_pinproc314_macos proc_board_macos_test
      USES_TERMINAL VERBATIM)
   add_custom_target(check_proc_host_strict_sandbox_macos
      COMMAND ${CMAKE_COMMAND} -E env VPMU_PROC_SANDBOX_STRICT_TEST=1
         ${_test_python} ${_src}/proc/tests/test_proc_host_macos.py
         ${_src}/proc/host/proc_host.py $<TARGET_FILE_DIR:proc_pinproc314_macos> $<TARGET_FILE:proc_board_macos_test>
      DEPENDS proc_pinproc314_macos proc_board_macos_test
      USES_TERMINAL VERBATIM)

   # Standalone lifecycle experiment: synthetic child processes only. It is not
   # connected to game::start and provides no sandbox or complete process-tree containment.
   add_executable(proc_process_macos_test
      ${_src}/proc/macos_process.cpp ${_src}/proc/tests/macos_process_test.cpp)
   set_target_properties(proc_process_macos_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
   add_custom_target(check_proc_process_macos
      COMMAND $<TARGET_FILE:proc_process_macos_test>
      DEPENDS proc_process_macos_test USES_TERMINAL VERBATIM)

   # Synthetic scene, PNG and WAV through the existing portable AV components.
    add_executable(proc_av_macos_test
      ${_src}/proc/tests/macos_av_test.cpp
      ${_src}/proc/av/av_decode.c ${_src}/proc/av/av_audio.cpp ${_src}/proc/av/av_draw.cpp
      ${_src}/proc/av/av_files.cpp ${_src}/proc/av/av_scene.cpp
       ${_src}/proc/av/av_video.cpp)
    vpmu_common_attach(proc_av_macos_test)
   set_target_properties(proc_av_macos_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
   add_custom_target(check_proc_av_macos
      COMMAND ${Python3_EXECUTABLE} ${_src}/proc/tests/test_av_macos.py $<TARGET_FILE:proc_av_macos_test>
      DEPENDS proc_av_macos_test USES_TERMINAL VERBATIM)

   # Opt-in decoder; VPX provides its FFmpeg libraries at runtime.
   if(PINMAME_PROC_MACOS_GAME_EXPERIMENT AND NOT PINMAME_PROC_MACOS_FFMPEG_EXPERIMENT)
      message(FATAL_ERROR "The experimental game starter needs the FFmpeg experiment")
   endif()
   if(PINMAME_PROC_MACOS_FFMPEG_EXPERIMENT)
      # Use the same verified release headers as the upstream Linux build.
      foreach(_release ${_PINMAME_PROC_FFMPEG})
         string(REPLACE " " ";" _release ${_release})
         list(GET _release 0 _major)
         if(_major STREQUAL "9")
            list(GET _release 1 _version)
            list(GET _release 2 _hash)
            _pinmame_proc_ffmpeg_headers(${_version} ${_hash} _ffmpeg_headers)
         endif()
      endforeach()
      if(NOT _ffmpeg_headers)
         message(FATAL_ERROR "Cannot obtain FFmpeg 9 headers; see PINMAME_PROC_FFMPEG_TARBALL")
      endif()
      file(WRITE ${CMAKE_BINARY_DIR}/vpmu_ffmpeg_builds.h "VPMU_FF(9)\n")
      add_library(proc_ffmpeg9 OBJECT ${_src}/proc/av/av_ffmpeg.cpp)
      set_target_properties(proc_ffmpeg9 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
      target_include_directories(proc_ffmpeg9 SYSTEM PRIVATE "${_ffmpeg_headers}")
      target_compile_definitions(proc_ffmpeg9 PRIVATE VPMU_FFMPEG=9)
      if(PINMAME_PROC_MACOS_FFMPEG_EXPERIMENT)
         target_include_directories(proc PRIVATE ${CMAKE_BINARY_DIR})
         target_compile_definitions(proc PRIVATE VPMU_PROC_FFMPEG=1)
      endif()
      if(PINMAME_PROC_MACOS_GAME_EXPERIMENT)
         set(_game_defs VPMU_MACOS_EXPERIMENTAL_GAME=1 VPMU_PROC_FFMPEG=1)
         target_sources(proc PRIVATE ${_src}/proc/macos_process.cpp)
         add_dependencies(proc proc_pinproc314_macos)
         target_compile_definitions(proc PRIVATE ${_game_defs})

         # Separate diagnostic harness: never replaces the installed plugin.
          add_executable(proc_tank_macos_harness ${_src}/proc/tests/macos_tank_harness.cpp
            ${_src}/proc/macos_process.cpp ${_src}/proc/proc_game.cpp ${_src}/proc/proc_av.cpp
            ${_src}/proc/proc_board.cpp ${_src}/proc/proc_link.cpp ${_src}/spooky/spooky_unpack.cpp
            ${_src}/proc/av/av_decode.c ${_src}/proc/av/av_audio.cpp ${_src}/proc/av/av_display.cpp
            ${_src}/proc/av/av_draw.cpp ${_src}/proc/av/av_files.cpp ${_src}/proc/av/av_scene.cpp
             ${_src}/proc/av/av_video.cpp ${_src}/proc/av/av_video_ffmpeg.cpp)
          vpmu_common_attach(proc_tank_macos_harness)
         target_include_directories(proc_tank_macos_harness PRIVATE ${CMAKE_BINARY_DIR})
         target_sources(proc_tank_macos_harness PRIVATE $<TARGET_OBJECTS:proc_ffmpeg9>)
         target_compile_definitions(proc_tank_macos_harness PRIVATE ${_game_defs})
         target_link_libraries(proc_tank_macos_harness PRIVATE z)
         add_dependencies(proc_tank_macos_harness proc_pinproc314_macos)
         set_target_properties(proc_tank_macos_harness PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
         add_custom_target(check_proc_runtime_missing_macos
            COMMAND ${Python3_EXECUTABLE} ${_src}/proc/tests/test_runtime_missing_macos.py
               $<TARGET_FILE:proc_tank_macos_harness>
            DEPENDS proc_tank_macos_harness USES_TERMINAL VERBATIM)
      endif()
      set(_ff "${PINMAME_PROC_MACOS_VPX_FRAMEWORKS}")
      if(_ff)
      if(NOT IS_ABSOLUTE "${_ff}" OR NOT IS_DIRECTORY "${_ff}")
         message(FATAL_ERROR "macOS video tests need VPX's Frameworks directory: ${_ff}")
      endif()
      add_executable(proc_video_macos_test ${_src}/proc/tests/macos_video_test.cpp
         ${_src}/proc/av/av_files.cpp ${_src}/proc/av/av_video.cpp ${_src}/proc/av/av_video_ffmpeg.cpp)
      target_include_directories(proc_video_macos_test PRIVATE ${CMAKE_BINARY_DIR})
      target_sources(proc_video_macos_test PRIVATE $<TARGET_OBJECTS:proc_ffmpeg9>)
      target_compile_definitions(proc_video_macos_test PRIVATE VPMU_PROC_FFMPEG=1)
      set_target_properties(proc_video_macos_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
      add_custom_target(check_proc_video_macos
         COMMAND ${CMAKE_COMMAND} -E env "VPMU_PROC_FFMPEG_LIBDIR=${_ff}"
             ${Python3_EXECUTABLE} ${_src}/proc/tests/test_video_macos.py
             $<TARGET_FILE:proc_video_macos_test>
         DEPENDS proc_video_macos_test USES_TERMINAL VERBATIM)
      add_custom_target(check_proc_ffmpeg_path_macos
         COMMAND ${Python3_EXECUTABLE} ${_src}/proc/tests/test_ffmpeg_path_macos.py
             $<TARGET_FILE:proc_video_macos_test> "${_ff}"
         DEPENDS proc_video_macos_test USES_TERMINAL VERBATIM)
      if(PINMAME_PROC_MACOS_VPX_FRAMEWORKS)
         add_custom_target(check_proc_vpx_ffmpeg_macos
            COMMAND ${Python3_EXECUTABLE} ${_src}/proc/tests/test_ffmpeg_vpx_macos.py
                $<TARGET_FILE:proc_video_macos_test> "${PINMAME_PROC_MACOS_VPX_FRAMEWORKS}"
            DEPENDS proc_video_macos_test USES_TERMINAL VERBATIM)
      endif()

       add_executable(proc_display_macos_test ${_src}/proc/tests/macos_display_test.cpp
         ${_src}/proc/proc_av.cpp ${_src}/proc/av/av_decode.c ${_src}/proc/av/av_audio.cpp
         ${_src}/proc/av/av_display.cpp ${_src}/proc/av/av_draw.cpp ${_src}/proc/av/av_files.cpp
          ${_src}/proc/av/av_scene.cpp ${_src}/proc/av/av_video.cpp ${_src}/proc/av/av_video_ffmpeg.cpp)
       vpmu_common_attach(proc_display_macos_test)
      target_include_directories(proc_display_macos_test PRIVATE ${CMAKE_BINARY_DIR})
      target_sources(proc_display_macos_test PRIVATE $<TARGET_OBJECTS:proc_ffmpeg9>)
      target_compile_definitions(proc_display_macos_test PRIVATE VPMU_PROC_FFMPEG=1)
      set_target_properties(proc_display_macos_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
      add_custom_target(check_proc_display_macos
         COMMAND ${CMAKE_COMMAND} -E env "VPMU_PROC_FFMPEG_LIBDIR=${_ff}"
             ${Python3_EXECUTABLE} ${_src}/proc/tests/test_video_macos.py
             $<TARGET_FILE:proc_video_macos_test> $<TARGET_FILE:proc_display_macos_test>
         DEPENDS proc_video_macos_test proc_display_macos_test USES_TERMINAL VERBATIM)

      # Diagnostic only: this measures VPMU's synthetic audio/video outputs,
      # not VPX's rendering queue or the Mac's physical audio/display latency.
       add_executable(proc_sync_macos_probe ${_src}/proc/tests/macos_sync_probe.cpp
         ${_src}/proc/proc_av.cpp ${_src}/proc/av/av_decode.c ${_src}/proc/av/av_audio.cpp
         ${_src}/proc/av/av_display.cpp ${_src}/proc/av/av_draw.cpp ${_src}/proc/av/av_files.cpp
         ${_src}/proc/av/av_scene.cpp ${_src}/proc/av/av_video.cpp ${_src}/proc/av/av_video_ffmpeg.cpp
          $<TARGET_OBJECTS:proc_ffmpeg9>)
       vpmu_common_attach(proc_sync_macos_probe)
      target_include_directories(proc_sync_macos_probe PRIVATE ${CMAKE_BINARY_DIR})
      target_compile_definitions(proc_sync_macos_probe PRIVATE VPMU_PROC_FFMPEG=1)
      set_target_properties(proc_sync_macos_probe PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
      add_custom_target(check_proc_sync_macos
         COMMAND ${CMAKE_COMMAND} -E env "VPMU_PROC_FFMPEG_LIBDIR=${_ff}"
             ${Python3_EXECUTABLE} ${_src}/proc/tests/test_sync_probe_macos.py
             $<TARGET_FILE:proc_sync_macos_probe>
         DEPENDS proc_sync_macos_probe USES_TERMINAL VERBATIM)

      # This synthetic game::start variant is compiled into the test executable only.
       add_executable(proc_game_macos_test ${_src}/proc/tests/macos_game_test.cpp
         ${_src}/proc/macos_process.cpp ${_src}/proc/proc_game.cpp ${_src}/proc/proc_av.cpp
         ${_src}/proc/av/av_decode.c ${_src}/proc/av/av_audio.cpp ${_src}/proc/av/av_display.cpp
         ${_src}/proc/av/av_draw.cpp ${_src}/proc/av/av_files.cpp ${_src}/proc/av/av_scene.cpp
          ${_src}/proc/av/av_video.cpp ${_src}/proc/av/av_video_ffmpeg.cpp)
       vpmu_common_attach(proc_game_macos_test)
      target_include_directories(proc_game_macos_test PRIVATE ${CMAKE_BINARY_DIR})
      target_sources(proc_game_macos_test PRIVATE $<TARGET_OBJECTS:proc_ffmpeg9>)
      target_compile_definitions(proc_game_macos_test PRIVATE VPMU_MACOS_SYNTHETIC_GAME_TEST=1
         VPMU_PROC_FFMPEG=1)
      set_target_properties(proc_game_macos_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
      add_custom_target(check_proc_game_macos
         COMMAND ${CMAKE_COMMAND} -E env "VPMU_PROC_FFMPEG_LIBDIR=${_ff}"
             ${Python3_EXECUTABLE} ${_src}/proc/tests/test_video_macos.py
             $<TARGET_FILE:proc_video_macos_test> $<TARGET_FILE:proc_display_macos_test>
            ${_src}/proc/tests/test_game_macos.py $<TARGET_FILE:proc_game_macos_test> $<TARGET_FILE:proc_board_macos_test>
            ${_test_python} ${_src}/proc/host/proc_host.py $<TARGET_FILE_DIR:proc_pinproc314_macos>
          DEPENDS proc_video_macos_test proc_display_macos_test proc_game_macos_test proc_board_macos_test proc_pinproc314_macos
          USES_TERMINAL VERBATIM)
      foreach(_test proc_video_macos_test proc_display_macos_test proc_sync_macos_probe proc_game_macos_test)
         target_link_options(${_test} PRIVATE "LINKER:-rpath,${_ff}")
      endforeach()
      endif()
   endif()
endfunction()
