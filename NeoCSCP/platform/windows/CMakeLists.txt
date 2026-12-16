# NeoCSCP Windows port: MSVC build entry (TEM-0420 slice 2).
#
# For one machine target, this builds the console executable
# neowin_<machine>: the portable CSCP core, the platform-independent part
# of NeoCSCP, and the Windows-only frontend (the OSD backend, the VM owner,
# the mailbox, the native Win32 backends, the entry point).  The four
# groups below are OBJECT libraries; the executable links them together.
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

# --- front: the core-facing translation units of the Windows frontend ---
# (OSD backend + VM owner + entry point; win_plan.py WIN_NEUTRAL_SOURCES).
# Compiled with the same neutral conditions as the core: _WIN32 stays
# undefined, the machine comes from the bridge defines, and the OSD
# prelude, the generated config prelude and the device set header are
# force-included (the mac -include device_header equivalent).  No /utf-8:
# these units include the CP932 core headers, like the core itself.
# They never include windows.h (see win_core_bridge.hpp).
set(_front_abs "")
foreach(_s IN LISTS NEOWIN_NEUTRAL_SOURCES)
  list(APPEND _front_abs "${NEOWIN_ROOT}/${_s}")
endforeach()
add_library(neowin_front OBJECT ${_front_abs})
target_include_directories(neowin_front PRIVATE
  "${NEOWIN_ROOT}/${NEOWIN_CONFIG_INCLUDE_DIR}"
  "${NEOWIN_ROOT}/src"
  "${NEOWIN_ROOT}/${NEOWIN_COMPAT_INCLUDE}"
  "${NEOWIN_ROOT}/NeoCSCP/include"
  "${NEOWIN_ROOT}/NeoCSCP"
  "${NEOWIN_ROOT}/NeoCSCP/render"
  "${NEOWIN_ROOT}/NeoCSCP/platform/windows")
target_compile_options(neowin_front PRIVATE
  /std:c++17 /EHsc /W3 /nologo
  ${NEOWIN_BRIDGE_DEFINES} ${NEOWIN_UNDEFINES}
  /FI${NEOWIN_ROOT}/${NEOWIN_OSD_PRELUDE}
  /FI${NEOWIN_CONFIG_PRELUDE}
  /FI${NEOWIN_ROOT}/${NEOWIN_DEVICE_HEADER})

# --- native: the real Win32 translation units of the frontend ---
# (mailbox spool + console/thread/window backends; WIN_NATIVE_SOURCES).
# Compiled with the compiler _WIN32.  They include no core header.
set(_native_abs "")
foreach(_s IN LISTS NEOWIN_NATIVE_SOURCES)
  list(APPEND _native_abs "${NEOWIN_ROOT}/${_s}")
endforeach()
add_library(neowin_native OBJECT ${_native_abs})
target_include_directories(neowin_native PRIVATE
  "${NEOWIN_ROOT}/NeoCSCP/platform/windows")
target_compile_options(neowin_native PRIVATE
  /std:c++17 /EHsc /W3 /nologo /utf-8)

# --- gRPC control plane (slice 7, optional) ---
# The plane links in only when the gRPC libraries are findable (a vcpkg
# toolchain with grpc installed). The default build (no toolchain) keeps
# working exactly as before: win_grpc_server.cpp compiles as a stub and
# --grpc-port fails with "gRPC support not built".
find_package(Protobuf CONFIG QUIET)
find_package(gRPC CONFIG QUIET)
if(Protobuf_FOUND AND gRPC_FOUND AND TARGET gRPC::grpc_cpp_plugin)
  set(NEOWIN_GRPC ON)
else()
  set(NEOWIN_GRPC OFF)
endif()
message(STATUS "neowin: grpc=${NEOWIN_GRPC}")
if(NEOWIN_GRPC)
  add_library(neowin_grpc_proto STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/neocscp_control.proto")
  target_link_libraries(neowin_grpc_proto PUBLIC
    protobuf::libprotobuf gRPC::grpc++)
  set_target_properties(neowin_grpc_proto PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
  get_target_property(_neowin_grpc_plugin gRPC::grpc_cpp_plugin LOCATION)
  protobuf_generate(TARGET neowin_grpc_proto LANGUAGE cpp)
  protobuf_generate(TARGET neowin_grpc_proto LANGUAGE grpc
    GENERATE_EXTENSIONS .grpc.pb.h .grpc.pb.cc
    PLUGIN "protoc-gen-grpc=${_neowin_grpc_plugin}")
  target_compile_definitions(neowin_front PRIVATE NEOWIN_HAS_GRPC=1)
  target_compile_definitions(neowin_native PRIVATE NEOWIN_HAS_GRPC=1)
  target_include_directories(neowin_native PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}")
  # The server TU (in neowin_native) includes <grpcpp/grpcpp.h>: give the
  # OBJECT library the proto target's usage requirements (the exe-level
  # link is too late for compilation).  PRIVATE keeps the final link
  # list unchanged (the exe still links neowin_grpc_proto directly).
  target_link_libraries(neowin_native PRIVATE neowin_grpc_proto)
  # The server TU includes the generated headers: order it after protoc.
  add_dependencies(neowin_native neowin_grpc_proto)
endif()

# --- the executable: a console main (no .rc, no WinMain) ---
add_executable(neowin_${NEOWIN_MACHINE})
# ole32: COM for the WASAPI render backend (win_os_audio.cpp, slice 5).
target_link_libraries(neowin_${NEOWIN_MACHINE} PRIVATE
  neowin_core neowin_common neowin_front neowin_native ole32)
if(NEOWIN_GRPC)
  target_link_libraries(neowin_${NEOWIN_MACHINE} PRIVATE neowin_grpc_proto)
endif()
