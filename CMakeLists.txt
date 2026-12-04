# =============================================================================
# Sega Rally Championship (PC, 1997, Direct3D) - static recompilation
#
#   py -3 tools/catalog.py     # function catalog -> work/functions.json
#   py -3 tools/run_lift.py    # lifted C        -> src/recomp/gen/
#   build.cmd                  # Windows x86 build -> build/rally.exe
#
# The PS Vita build (vita/) compiles the same runtime and generated C.
# =============================================================================
cmake_minimum_required(VERSION 3.20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(segarally C)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "the port needs a 32-bit target (guest pointers are host pointers): use build.cmd (vcvars32)")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(PCRECOMP_RT ${CMAKE_SOURCE_DIR}/third_party/pcrecomp/runtime/recomp32)
set(GEN_DIR ${CMAKE_SOURCE_DIR}/src/recomp/gen)
file(GLOB GEN_SOURCES CONFIGURE_DEPENDS "${GEN_DIR}/*.c")
if(NOT GEN_SOURCES)
  message(FATAL_ERROR "src/recomp/gen is empty: run `py -3 tools/run_lift.py` first (README)")
endif()

file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/runtime/*.c")
set(PLATFORM_SOURCES src/platform/win32/plat_win.c)

# The game's own icon on rally.exe, taken from the user's RALLYD3D.EXE at
# build time (game material: never in the repository).
set(ICON_SOURCES)
set(GAME_EXE ${CMAKE_SOURCE_DIR}/_Game/RALLYD3D.EXE)
if(MSVC AND EXISTS ${GAME_EXE})
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    enable_language(RC)
    add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/rally_icon.rc ${CMAKE_BINARY_DIR}/rally_icon.ico
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/extract_icon.py ${GAME_EXE}
              ${CMAKE_BINARY_DIR}/rally_icon.ico ${CMAKE_BINARY_DIR}/rally_icon.rc
      DEPENDS ${GAME_EXE} ${CMAKE_SOURCE_DIR}/tools/extract_icon.py)
    set(ICON_SOURCES ${CMAKE_BINARY_DIR}/rally_icon.rc)
  endif()
endif()

add_executable(rally ${RUNTIME_SOURCES} ${PLATFORM_SOURCES} ${GEN_SOURCES} ${ICON_SOURCES})
target_include_directories(rally PRIVATE src/runtime ${GEN_DIR} ${PCRECOMP_RT} third_party/dr_libs)
target_compile_definitions(rally PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)

if(MSVC)
  target_compile_options(rally PRIVATE /FI${CMAKE_SOURCE_DIR}/src/runtime/rally_config.h)
  set(GEN_OPT "/O2" CACHE STRING "optimisation for the generated C")
  set_source_files_properties(${GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "/w;${GEN_OPT};/bigobj")
  set_source_files_properties(${RUNTIME_SOURCES} ${PLATFORM_SOURCES} PROPERTIES COMPILE_OPTIONS "/W3")
  # The guest's code VAs (0x401000..0x520000) must never be host addresses:
  # link the host high and keep the low range free.
  target_link_options(rally PRIVATE /BASE:0x60000000 /DYNAMICBASE:NO /LARGEADDRESSAWARE
                                    /STACK:0x800000 /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
  target_link_libraries(rally PRIVATE winmm opengl32 psapi)
else()
  target_compile_options(rally PRIVATE -include ${CMAKE_SOURCE_DIR}/src/runtime/rally_config.h
                                       -fno-strict-aliasing -fwrapv)
  set_source_files_properties(${GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-w;-O2")
endif()

option(RALLY_TRACE "record a ring buffer of lifted function entries" OFF)
if(RALLY_TRACE)
  target_compile_definitions(rally PRIVATE RECOMP_TRACE=1)
endif()
