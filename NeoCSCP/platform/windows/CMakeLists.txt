# NeoCSCP Windows port: MSVC build entry (TEM-0420 slice 1).
#
# Slice 1 compiles, for one machine target, the portable CSCP core plus
# the platform-independent part of NeoCSCP.  There is no link step yet:
# the OSD implementation and the entry point arrive in step 2, so both
# libraries below are OBJECT libraries (compile only).
#
# The source composition and the preprocessor definitions are NOT
# written here.  They are derived mechanically from
# vc++2017/{machine}.vcxproj and src/vm/{machine} by win_plan.py (the
# same tools/neocscp/machine_plan.py derivation the mac build uses),
# which runs at configure time and writes win_plan.cmake into the
# binary dir.  This file only maps the plan onto MSVC flags; the flag
# correspondence with the mac build is documented in README.md.
#
# Configure and build from the command line (no IDE):
#   cmake -S . -B build -G "Visual Studio 17 2022" -A x64
#   cmake --build build --config Release --parallel
# or run build.cmd, which does both and keeps the full log.

cmake_minimum_required(VERSION 3.24)

project(neowin CXX)

set(NEOWIN_MACHINE "x1turbo" CACHE STRING
    "machine target: the stem of vc++2017/{machine}.vcxproj")

find_package(Python3 COMPONENTS Interpreter REQUIRED)

get_filename_component(NEOWIN_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)

set(NEOWIN_PRELUDE_DIR "${CMAKE_BINARY_DIR}/prelude")
set(NEOWIN_PLAN_CMAKE "${CMAKE_BINARY_DIR}/win_plan.cmake")

execute_process(
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/win_plan.py"
    --machine "${NEOWIN_MACHINE}"
    --prelude-dir "${NEOWIN_PRELUDE_DIR}"
    --cmake-out "${NEOWIN_PLAN_CMAKE}"
  WORKING_DIRECTORY "${NEOWIN_ROOT}"
  RESULT_VARIABLE _plan_rc
  OUTPUT_VARIABLE _plan_json
  ERROR_VARIABLE _plan_err
)
if(NOT _plan_rc EQUAL 0)
  message(FATAL_ERROR "win_plan.py failed for ${NEOWIN_MACHINE}: ${_plan_err}")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/win_plan.json" "${_plan_json}")
include("${NEOWIN_PLAN_CMAKE}")

message(STATUS "neowin: machine=${NEOWIN_MACHINE} device=${NEOWIN_DEVICE_NAME}")

# --- core: the portable core of the machine + its generated config TU ---
set(_core_abs "")
foreach(_s IN LISTS NEOWIN_CORE_SOURCES)
  list(APPEND _core_abs "${NEOWIN_ROOT}/${_s}")
endforeach()
list(APPEND _core_abs "${NEOWIN_ROOT}/${NEOWIN_CONFIG_SOURCE}")
add_library(neowin_core OBJECT ${_core_abs})
target_include_directories(neowin_core PRIVATE
  "${NEOWIN_ROOT}/${NEOWIN_CONFIG_INCLUDE_DIR}"
  "${NEOWIN_ROOT}/src"
  "${NEOWIN_ROOT}/${NEOWIN_COMPAT_INCLUDE}")
target_compile_options(neowin_core PRIVATE
  /std:c++17 /EHsc /W3 /nologo
  ${NEOWIN_DEFINES} ${NEOWIN_UNDEFINES}
  /FI${NEOWIN_ROOT}/${NEOWIN_OSD_PRELUDE}
  /FI${NEOWIN_CONFIG_PRELUDE})
# NOTE: no /utf-8 for the core.  The core carries CP932-encoded files
# (Shift-JIS comments and literals); MSVC reads them in the system
# code page, which is CP932 on the build host.  /utf-8 would misread
# them.  The prelude paths above assume no spaces in the checkout path.

# --- common: the platform-independent part of NeoCSCP ---
# (render backend + shared gui + shared src/ modules; no core headers,
# so no machine defines and no config prelude are applied)
set(_common_abs "")
foreach(_s IN LISTS NEOWIN_COMMON_SOURCES)
  list(APPEND _common_abs "${NEOWIN_ROOT}/${_s}")
endforeach()
add_library(neowin_common OBJECT ${_common_abs})
target_include_directories(neowin_common PRIVATE
  "${NEOWIN_ROOT}/NeoCSCP/include"
  "${NEOWIN_ROOT}/NeoCSCP"
  "${NEOWIN_ROOT}/NeoCSCP/render")
target_compile_options(neowin_common PRIVATE
  /std:c++17 /EHsc /W3 /nologo /utf-8)
# NOTE: /utf-8 here because the shared headers carry UTF-8 text
# without a BOM; without it MSVC would misread them (C4828).
