cmake_minimum_required(VERSION 3.20)
project(rtpmidid)

# Add option to enable/disable tests
option(ENABLE_TESTS "Enable tests" ON)
# Compile RFC 6295 recovery journal support into librtpmidid. ON by default;
# build with -DLIBRTPMIDID_ENABLE_JOURNALING=OFF to compile it out.
option(LIBRTPMIDID_ENABLE_JOURNALING "Enable RFC 6295 recovery journaling" ON)
# Build coverage-guided libFuzzer targets (requires Clang with libFuzzer).
option(ENABLE_LIBFUZZER "Build Clang libFuzzer coverage-guided targets" OFF)
# Experimental headless CLAP MIDI sink plugin and CLI harness.
option(ENABLE_CLAP_MIDI_SINK "Build experimental CLAP MIDI sink plugin" OFF)
if (LIBRTPMIDID_ENABLE_JOURNALING)
  set(LIBRTPMIDID_ENABLE_JOURNALING_VALUE 1)
else()
  set(LIBRTPMIDID_ENABLE_JOURNALING_VALUE 0)
endif()
message(STATUS "Recovery journaling: ${LIBRTPMIDID_ENABLE_JOURNALING}")
# option to enable precompiled headers
option(ENABLE_PCH "Enable precompiled headers" ON)
# option to easy use clang compiler
option(USE_CLANG "Use clang compiler" OFF)
# option force the linker, default mold, if not found lld, if not found default
set(LDD "auto" CACHE STRING "Use ldd linker (mold | lld | auto)")
# option to use C++20 instead of C++17. With C++20 no need for FMT
set(CPP_VERSION "auto" CACHE STRING "Use given C++  version. 17 and 20 supported")
# option to force use fmt, depends on CPP20
set(USE_FMT "auto" CACHE STRING "Use fmt library (ON | OFF | auto)")
# option to set log level: 1=debug, 2=info, 3=warning, 4=error
# Set from CLI with: cmake -DLOG_LEVEL=2 ..
set(LOG_LEVEL "1" CACHE STRING "Set log level (1=debug, 2=info, 3=warning, 4=error)")

# if CPP is "auto", check if C++20 is available and set it
if (CPP_VERSION STREQUAL "auto" OR CPP_VERSION STREQUAL "auto")
  message(STATUS "Checking for C++20 support")
  include(CheckIncludeFileCXX)
  CHECK_INCLUDE_FILE_CXX("format" HAVE_FORMAT)
  if (HAVE_FORMAT)
    set(CPP_VERSION "20")
  else()
    set(CPP_VERSION "17")
  endif()
endif()

if (CPP_VERSION STREQUAL "20" AND USE_FMT STREQUAL "auto")
  set(USE_FMT "OFF")
endif()
if (USE_FMT STREQUAL "auto")
  set(USE_FMT "ON")
endif()

if (USE_FMT STREQUAL "ON")
  message(STATUS "Using fmt library")
else()
  message(STATUS "Not using fmt library")
endif()

if (USE_CLANG)
  set (CMAKE_CXX_COMPILER "clang++")
  set (CMAKE_C_COMPILER "clang")
  message(STATUS "Using clang compiler")
endif()

add_definitions("-std=c++${CPP_VERSION} -Wall -Werror")
add_definitions(-DLIBRTPMIDID_ENABLE_JOURNALING=${LIBRTPMIDID_ENABLE_JOURNALING_VALUE})

if (ENABLE_LIBFUZZER)
  if (NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "ENABLE_LIBFUZZER requires Clang: pass -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang")
  endif()
  message(STATUS "Building Clang libFuzzer targets (ASan+UBSan instrumented)")
  add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

set (CMAKE_LINKER_FLAGS_DEBUG "${CMAKE_LINKER_FLAGS_DEBUG} -fno-omit-frame-pointer")
message(STATUS "Build type ${CMAKE_BUILD_TYPE}")

# if debug build add -O0
if (CMAKE_BUILD_TYPE STREQUAL "Debug")
  add_definitions ("-O0 -g")
else()
  add_definitions ("-O2")
endif()

# if mold installed, use it
if (LDD STREQUAL "auto")
  find_program(MOLD mold)
  if (MOLD)
    message(STATUS "Using mold linker")
    add_link_options("-fuse-ld=lld")
  else()
    find_program(LLD lld)
    if (LLD)
      message(STATUS "Using lld linker")
      add_link_options("-fuse-ld=lld")
    else()
      message(STATUS "Using default linker. Other options are mold and lld.")
    endif()
  endif()
elseif (LLD STREQUAL "mold")
  find_program(MOLD mold)
  if (MOLD)
    message(STATUS "Using mold linker")
    add_link_options("-fuse-ld=lld")
  else()
    message(FATAL_ERROR "mold linker not found")
  endif()
elseif (LLD STREQUAL "lld")
  find_program(LLD lld)
  if (LLD)
    message(STATUS "Using lld linker")
    add_link_options("-fuse-ld=lld")
  else()
    message(FATAL_ERROR "lld linker not found")
  endif()
endif()


if (ENABLE_PCH)
  # show a log message
  message(STATUS "Precompiled headers enabled")
else(ENABLE_PCH)
  # show a log message
  message(STATUS "Precompiled headers disabled")
endif(ENABLE_PCH)

include(FindPkgConfig)
pkg_check_modules(AVAHI REQUIRED avahi-client)
if (USE_FMT STREQUAL "ON")
  pkg_check_modules(FMT REQUIRED fmt)
  add_definitions(-DUSE_LIBFMT)
else()
  # create compatible definitions that are empty  
  set(FMT_LIBRARIES "")
  set(FMT_INCLUDE_DIRS "")
  set(FMT_CFLAGS_OTHER "")
endif()
if(NOT LIBS_ONLY)
  pkg_check_modules(ALSA REQUIRED alsa)
endif(NOT LIBS_ONLY)


find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(JSON_GENERATED_DIR ${CMAKE_BINARY_DIR}/generated)
set(JSON_MODEL_HEADERS
    ${CMAKE_SOURCE_DIR}/src/command_results.hpp
    ${CMAKE_SOURCE_DIR}/src/peer_status_models.hpp
    ${CMAKE_SOURCE_DIR}/src/midipeer.hpp
    ${CMAKE_SOURCE_DIR}/src/device_list.hpp
    ${CMAKE_SOURCE_DIR}/src/alsa_commands.hpp
    ${CMAKE_SOURCE_DIR}/src/device_commands.hpp
    ${CMAKE_SOURCE_DIR}/src/control_commands.hpp
    ${CMAKE_SOURCE_DIR}/src/control_socket.hpp
    ${CMAKE_SOURCE_DIR}/src/web.hpp)
set(JSON_GENERATED_OUTPUTS)
set(JSON_GENERATED_SOURCES)
foreach(json_model_header IN LISTS JSON_MODEL_HEADERS)
  get_filename_component(json_model_stem ${json_model_header} NAME_WE)
  list(APPEND JSON_GENERATED_OUTPUTS
       ${JSON_GENERATED_DIR}/${json_model_stem}_json.hpp
       ${JSON_GENERATED_DIR}/${json_model_stem}_json.cpp)
  list(APPEND JSON_GENERATED_SOURCES
       ${JSON_GENERATED_DIR}/${json_model_stem}_json.cpp)
endforeach()
add_custom_command(
  OUTPUT ${JSON_GENERATED_OUTPUTS}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/json_to_cpp.py
          --input ${JSON_MODEL_HEADERS}
          --header ${JSON_GENERATED_DIR}
          --source ${JSON_GENERATED_DIR}
  DEPENDS ${CMAKE_SOURCE_DIR}/scripts/json_to_cpp.py ${JSON_MODEL_HEADERS}
  COMMENT "Generating typed JSON serializers"
  VERBATIM)
add_custom_target(rtpmidid_json_generated
  DEPENDS ${JSON_GENERATED_OUTPUTS})

include_directories(${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/include
                    ${JSON_GENERATED_DIR})
enable_testing()

# The version comes from git tags, but a package build passes it in the
# environment (RTPMIDID_VERSION): inside a container the checkout may be a git
# worktree whose .git points outside the mounted source, and git refuses it.
if (DEFINED ENV{RTPMIDID_VERSION} AND NOT "$ENV{RTPMIDID_VERSION}" STREQUAL "")
  set(RTPMIDID_VERSION "$ENV{RTPMIDID_VERSION}")
else()
  execute_process(
    COMMAND bash -c "git describe --match \"v[0-9]*\" --tags --abbrev=5 HEAD | sed 's/^v//g' | sed 's/-/~/g' | tr -d '\n'"
    OUTPUT_VARIABLE RTPMIDID_VERSION
  )
endif()
if ("${RTPMIDID_VERSION}" STREQUAL "")
  message(FATAL_ERROR "Cannot determine version; set RTPMIDID_VERSION or build from a git checkout with tags")
endif()
add_definitions(-DRTPMIDID_VERSION=\"${RTPMIDID_VERSION}\")
add_definitions(-DLOG_LEVEL=${LOG_LEVEL})
message(STATUS "Version ${RTPMIDID_VERSION}")
message(STATUS "Log level ${LOG_LEVEL} (1=debug, 2=info, 3=warning, 4=error)")

add_subdirectory(lib)
if (ENABLE_CLAP_MIDI_SINK)
  add_subdirectory(experimental/clap-midi-sink)
endif()
if(NOT LIBS_ONLY)
  add_subdirectory(src)
endif(NOT LIBS_ONLY)

if (ENABLE_TESTS STREQUAL "ON")
  add_subdirectory(tests)
endif()

if (ENABLE_LIBFUZZER)
  set(LIBFUZZER_TARGETS fuzz_rtppeer_midi fuzz_rtppeer_control fuzz_session fuzz_packet)
  if (LIBRTPMIDID_ENABLE_JOURNALING)
    list(APPEND LIBFUZZER_TARGETS fuzz_journal)
  endif()
  foreach(fuzz_target IN LISTS LIBFUZZER_TARGETS)
    add_executable(${fuzz_target} tests/${fuzz_target}.cpp)
    target_link_libraries(${fuzz_target} rtpmidid-shared ${FMT_LIBRARIES})
    target_compile_options(${fuzz_target} PRIVATE -fsanitize=fuzzer)
    target_link_options(${fuzz_target} PRIVATE -fsanitize=fuzzer)
  endforeach()
endif()
