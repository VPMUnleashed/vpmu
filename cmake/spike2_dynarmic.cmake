# ---------------------------------------------------------------------------
#  dynarmic's patches: src/spike2/dynarmic/*.patch, on azahar-emu/dynarmic a466015
#    0001  constant propagation keeps a flag-setting AND/EOR/OR or NOT: folding one away handed
#          its GetNZCVFromOp an op it cannot take flags from (an assert, so a crash)
#    0002  the A32 NEON VADDHN, VRADDHN, VSUBHN and VRSUBHN (a466015 has them commented out)
#    0003  the A32 decode table built without a copy of every matcher for each of its entries
#    0004  x64: a hook told of each A32 block translated, Precompile (translates a block ahead of its first run,
#          refusing a descriptor the build cannot make), DescriptorFormat, and translation timing and code-cache counts
#  When the build is configured each one is checked on the checkout (git apply): one that is there
#  is left alone, one that is not is applied, one that fits neither way stops the configure.
# ---------------------------------------------------------------------------

set(_SPIKE2_DYNARMIC_PATCHES_DIR ${CMAKE_CURRENT_LIST_DIR}/../src/spike2/dynarmic)

function(spike2_dynarmic_patches dynarmic_dir)
   file(GLOB _patches ${_SPIKE2_DYNARMIC_PATCHES_DIR}/*.patch)
   list(SORT _patches)
   if(NOT _patches)
      return()
   endif()
   find_package(Git QUIET)
   if(NOT GIT_FOUND)
      message(FATAL_ERROR "dynarmic: git is needed to check and apply src/spike2/dynarmic's patches to ${dynarmic_dir}")
   endif()
   foreach(_p IN LISTS _patches)
      get_filename_component(_name ${_p} NAME)
      execute_process(COMMAND ${GIT_EXECUTABLE} apply --reverse --check ${_p}
         WORKING_DIRECTORY ${dynarmic_dir} RESULT_VARIABLE _there OUTPUT_QUIET ERROR_QUIET)
      if(_there EQUAL 0)
         continue()
      endif()
      execute_process(COMMAND ${GIT_EXECUTABLE} apply ${_p}
         WORKING_DIRECTORY ${dynarmic_dir} RESULT_VARIABLE _rc ERROR_VARIABLE _err)
      if(NOT _rc EQUAL 0)
         message(FATAL_ERROR "dynarmic: ${_name} does not apply to ${dynarmic_dir} (azahar-emu/dynarmic a466015 is expected):\n${_err}")
      endif()
      message(STATUS "dynarmic: applied ${_name} to ${dynarmic_dir}")
   endforeach()
endfunction()
