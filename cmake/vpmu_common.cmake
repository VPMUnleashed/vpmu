# VPMU's code shared by its subsystems (src/vpmu_common): the pixel helpers and the precise sleep are headers
# (vpmu_pixels.h, vpmu_sleep.h); the picture files' decoder (vpmu_image.cpp, stb_image) is built once, into an object
# library each subsystem that uses it adds to its consumer (P-ROC's American Pinball display, Chicago Gaming's FunHouse
# 2.0 panels). The subsystems' own .cmake files include this one: a top-level CMakeLists need not.
#
#   vpmu_common_attach(<consumer target>)   the decoder's objects, once per consumer, however many subsystems ask

include_guard(GLOBAL)

set(_VPMU_COMMON_LIST_DIR ${CMAKE_CURRENT_LIST_DIR})

function(vpmu_common_attach target)
   if(NOT TARGET vpmu_common)
      add_library(vpmu_common OBJECT ${_VPMU_COMMON_LIST_DIR}/../src/vpmu_common/vpmu_image.cpp)
      set_target_properties(vpmu_common PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
      if(MSVC)
         # the runtime library the consumer uses
         get_target_property(_rt ${target} MSVC_RUNTIME_LIBRARY)
         if(_rt)
            set_target_properties(vpmu_common PROPERTIES MSVC_RUNTIME_LIBRARY "${_rt}")
         endif()
         target_compile_options(vpmu_common PRIVATE /W3 /Zc:__cplusplus)
      endif()
   endif()
   get_property(_attached TARGET ${target} PROPERTY VPMU_COMMON_ATTACHED)
   if(NOT _attached)
      target_sources(${target} PRIVATE $<TARGET_OBJECTS:vpmu_common>)
      set_property(TARGET ${target} PROPERTY VPMU_COMMON_ATTACHED TRUE)
   endif()
endfunction()
