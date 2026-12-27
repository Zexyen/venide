# Armored Core V (Xbox 360), recompiled with ReXGlue. See ../../README.md.

cmake_minimum_required(VERSION 3.25)
project(acv LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Built from source: the prebuilt Linux SDK only works with libstdc++ 13.
set(REXSDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../rexglue-sdk" CACHE PATH "ReXGlue SDK source")
if(EXISTS "${REXSDK_DIR}/lib/cmake/rexglue")
  # The SDK's own package, for the Windows build of ../release/release.sh. REXGLUE_TOOL runs on the build machine.
  find_package(rexglue REQUIRED CONFIG PATHS "${REXSDK_DIR}" NO_DEFAULT_PATH)
  set_target_properties(rex::rexglue PROPERTIES IMPORTED_LOCATION_RELEASE "${REXGLUE_TOOL}")
else()
  if(NOT EXISTS "${REXSDK_DIR}/thirdparty/sdl3/CMakeLists.txt")
    message(FATAL_ERROR
      "ReXGlue SDK not found in ${REXSDK_DIR}.\n"
      "Run: git submodule update --init --recursive --checkout --depth 1 xbox360/rexglue-sdk")
  endif()

  # Fixes that the SDK does not have yet. A patch that reverses cleanly is already applied.
  file(GLOB patches "${CMAKE_CURRENT_SOURCE_DIR}/../patches/*.patch")
  foreach(patch IN LISTS patches)
    execute_process(COMMAND git apply --reverse --check "${patch}"
      WORKING_DIRECTORY "${REXSDK_DIR}" RESULT_VARIABLE missing ERROR_QUIET)
    if(missing)
      execute_process(COMMAND git apply "${patch}"
        WORKING_DIRECTORY "${REXSDK_DIR}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
  endforeach()
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
endif()

# Codegen runs before any other target, so without the game not even the tool that extracts it builds.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/default.xex")
  message(STATUS "acv: skipped (no assets/default.xex; extract the game, then configure again)")
  return()
endif()
# The hooks patch code at the addresses of the update.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/default.xexp")
  message(FATAL_ERROR "acv: no assets/default.xexp. Title Update 3 is needed, see ../../README.md.")
endif()
rexglue_project(acv OUTPUT_DIR generated/default)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(acv_common OBJECT src/acv_hooks.cpp src/affogato.cpp src/frame_rate.cpp src/mouse_look.cpp src/wide_screen.cpp)
rexglue_setup_host_library(acv_common)

if(WIN32)
  add_executable(acv WIN32 src/main.cpp)
else()
  add_executable(acv src/main.cpp)
endif()
rexglue_setup_target(acv)
target_link_libraries(acv PRIVATE acv_common)
