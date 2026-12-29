cmake_minimum_required(VERSION 3.24)

project(
  omnibuf_gamemaker
  VERSION 0.1.0
  DESCRIPTION "OmniBuf v1 DRAFT-1 runtime and C99 native extension for GameMaker"
  LANGUAGES C
)

option(OMNIBUF_GM_BUILD_TESTS "Build C99 unit tests and conformance adapter" ${PROJECT_IS_TOP_LEVEL})
option(OMNIBUF_GM_BUILD_BENCH "Build PeerUpdate benchmark suite" ${PROJECT_IS_TOP_LEVEL})
option(OMNIBUF_GM_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

if(PROJECT_IS_TOP_LEVEL)
  if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
  endif()
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

if(MSVC)
  set(OMNIBUF_GM_WARN_FLAGS /W4)
else()
  set(OMNIBUF_GM_WARN_FLAGS
    -Wall
    -Wextra
    -Wpedantic
    -Werror
    -Wshadow
    -Wundef
    -Wstrict-prototypes
    -Wmissing-prototypes
  )
endif()

set(OMNIBUF_GM_SAN_FLAGS "")
if(OMNIBUF_GM_ENABLE_SANITIZERS AND NOT MSVC)
  list(APPEND OMNIBUF_GM_SAN_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

function(omnibuf_gm_configure_target target_name)
  set_target_properties(${target_name} PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  target_compile_options(${target_name} PRIVATE ${OMNIBUF_GM_WARN_FLAGS} ${OMNIBUF_GM_SAN_FLAGS})
  if(MSVC)
    target_compile_definitions(${target_name} PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
  if(OMNIBUF_GM_ENABLE_SANITIZERS AND NOT MSVC)
    target_link_options(${target_name} PRIVATE ${OMNIBUF_GM_SAN_FLAGS})
  endif()
  if(UNIX AND NOT APPLE)
    target_link_libraries(${target_name} PRIVATE m)
  endif()
endfunction()

set(OMNIBUF_GM_CORE_SOURCES
  native/src/ob_wire.c
  native/src/ob_blind.c
  native/src/ob_opaque.c
  native/src/ob_struct.c
  native/src/ob_gm_ffi.c
)

# Static library for unit tests, conformance adapter, and benchmarks
add_library(omnibuf_gm_static STATIC ${OMNIBUF_GM_CORE_SOURCES})
target_include_directories(omnibuf_gm_static
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native/include>
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/native/src
)
omnibuf_gm_configure_target(omnibuf_gm_static)

# Shared library exposing GameMaker FFI symbols (libomnibuf_gm.dylib / .so / .dll)
add_library(omnibuf_gm SHARED ${OMNIBUF_GM_CORE_SOURCES})
target_include_directories(omnibuf_gm
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/native/include>
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/native/src
)
target_compile_definitions(omnibuf_gm PRIVATE OMNIBUF_GM_BUILDING_DLL=1)
set_target_properties(omnibuf_gm PROPERTIES
  C_VISIBILITY_PRESET hidden
  OUTPUT_NAME "omnibuf_gm"
)
if(WIN32)
  set_target_properties(omnibuf_gm PROPERTIES PREFIX "")
elseif(APPLE)
  set_target_properties(omnibuf_gm PROPERTIES
    MACOSX_RPATH ON
    INSTALL_NAME_DIR "@loader_path"
  )
endif()
omnibuf_gm_configure_target(omnibuf_gm)

if(OMNIBUF_GM_BUILD_TESTS)
  enable_testing()

  add_executable(test_omnibuf_gm native/tests/test_omnibuf_gm.c)
  target_include_directories(test_omnibuf_gm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/native/src)
  target_link_libraries(test_omnibuf_gm PRIVATE omnibuf_gm_static)
  omnibuf_gm_configure_target(test_omnibuf_gm)
  add_test(NAME test_omnibuf_gm COMMAND test_omnibuf_gm)

  add_executable(conformance-gm native/conformance/conformance_gm.c)
  target_link_libraries(conformance-gm PRIVATE omnibuf_gm_static)
  omnibuf_gm_configure_target(conformance-gm)
endif()

if(OMNIBUF_GM_BUILD_BENCH)
  # Benchmark-only protobuf-c v1.5.2 runtime + generated PeerUpdate descriptors.
  # Runtime targets (omnibuf_gm, omnibuf_gm_static, test_omnibuf_gm, conformance-gm)
  # remain 100% zero-dependency.
  add_library(omnibuf_gm_bench_protobuf_c STATIC
    native/benchmarks/third_party/protobuf-c/protobuf-c.c
    native/benchmarks/third_party/protobuf-c/peer.pb-c.c
  )
  set_target_properties(omnibuf_gm_bench_protobuf_c PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  target_include_directories(omnibuf_gm_bench_protobuf_c
    SYSTEM PUBLIC
      ${CMAKE_CURRENT_SOURCE_DIR}/native/benchmarks/third_party/protobuf-c
  )
  if(MSVC)
    target_compile_definitions(omnibuf_gm_bench_protobuf_c PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(omnibuf_gm_bench_protobuf_c PRIVATE -O3 -DNDEBUG -w)
  endif()

  add_executable(omnibuf_gm_bench native/benchmarks/bench_gm.c)
  target_link_libraries(omnibuf_gm_bench PRIVATE omnibuf_gm_static omnibuf_gm_bench_protobuf_c)
  omnibuf_gm_configure_target(omnibuf_gm_bench)
  if(NOT MSVC)
    target_compile_options(omnibuf_gm_bench PRIVATE -O3 -DNDEBUG)
  endif()
  target_compile_definitions(omnibuf_gm_bench
    PRIVATE OMNIBUF_GM_BENCH_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/testdata/benchmarks.json"
  )
endif()
