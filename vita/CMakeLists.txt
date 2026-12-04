# PS Vita build: the same runtime and generated C as the Windows build, on
# vitaGL / sceCtrl / sceAudioOut (vita/plat_vita.c). Built in WSL with the
# softfp VitaSDK that has vitaGL: vita/build.sh, then vita/package.sh.
cmake_minimum_required(VERSION 3.15)
project(segarally_vita C)

set(ROOT ${CMAKE_SOURCE_DIR}/..)
set(GEN_DIR ${ROOT}/src/recomp/gen)
file(GLOB GEN_SOURCES CONFIGURE_DEPENDS "${GEN_DIR}/*.c")
if(NOT GEN_SOURCES)
  message(FATAL_ERROR "src/recomp/gen is empty: run `py -3 tools/run_lift.py` first")
endif()
file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS "${ROOT}/src/runtime/*.c")

add_executable(segarally_vita ${RUNTIME_SOURCES} ${GEN_SOURCES} plat_vita.c)
target_include_directories(segarally_vita PRIVATE ${ROOT}/src/runtime ${GEN_DIR}
                           ${ROOT}/third_party/pcrecomp/runtime/recomp32 ${ROOT}/third_party/dr_libs)

# -fsigned-char: x86 code assumes a signed char. -fno-strict-aliasing and
# -fwrapv: the lifted code type-puns memory and relies on wrapping.
target_compile_options(segarally_vita PRIVATE -include ${ROOT}/src/runtime/rally_config.h
    -fsigned-char -fno-strict-aliasing -fwrapv -Wno-int-conversion -Wno-incompatible-pointer-types
    -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -g)
set_source_files_properties(${GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2;-w")
set_source_files_properties(${RUNTIME_SOURCES} plat_vita.c PROPERTIES COMPILE_OPTIONS "-O2")

target_link_libraries(segarally_vita
    vitaGL vitashark mathneon SceShaccCgExt taihen_stub
    SceDisplay_stub SceGxm_stub SceKernelThreadMgr_stub SceKernelDmacMgr_stub
    SceAppMgr_stub SceAppUtil_stub SceCommonDialog_stub SceCtrl_stub SceAudio_stub
    ScePower_stub SceShaccCg_stub SceSysmodule_stub SceIofilemgr_stub
    stdc++ m c
)
