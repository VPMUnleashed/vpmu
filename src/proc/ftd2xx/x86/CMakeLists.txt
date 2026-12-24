# VPMU's stand-in for FTDI's D2XX library, 32-bit: for a 32-bit program of a P-ROC game's maker that VPMU runs as the
# game calls it (Bride of Pinbot 2.0's PinMAME, pinmamep.exe, which imports FTD2XX.dll by FTDI's ordinals:
# ftd2xx_vpmu32.def). The same device as the 64-bit one (ftd2xx_vpmu.cpp), without the video decoder the host uses.
# Built by cmake/proc.cmake as a project of its own for Win32, into <its build (VPMU_FTD2XX_X86_BUILD)>/<config>, beside
# the 64-bit one as ftd2xx32.dll: the plugin folder is one folder of files (the package, the setup and its file list).
# Add a game copies it beside the program as FTD2XX.dll, the name the program imports
cmake_minimum_required(VERSION 3.16)
project(vpmu_ftd2xx_x86 CXX)

if(NOT VPMU_FTD2XX_X86_BUILD)
   set(VPMU_FTD2XX_X86_BUILD ${CMAKE_BINARY_DIR})
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
   message(FATAL_ERROR "the 32-bit ftd2xx.dll is built for Win32 (-A Win32)")
endif()
add_library(ftd2xx32 SHARED ${CMAKE_CURRENT_LIST_DIR}/../ftd2xx_vpmu.cpp ${CMAKE_CURRENT_LIST_DIR}/../ftd2xx_vpmu32.def)
set_target_properties(ftd2xx32 PROPERTIES
   OUTPUT_NAME ftd2xx32
   CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
   MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"   # no runtime to install beside it
   RUNTIME_OUTPUT_DIRECTORY ${VPMU_FTD2XX_X86_BUILD}/$<CONFIG>
)
target_compile_options(ftd2xx32 PRIVATE /EHsc /W4 /Zc:__cplusplus)
target_compile_definitions(ftd2xx32 PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(ftd2xx32 PRIVATE ws2_32 ole32)
