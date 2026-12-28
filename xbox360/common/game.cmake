# The build of a game. The CMakeLists.txt of each game includes it after project().

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Built from source: the prebuilt Linux SDK only works with libstdc++ 13.
set(REXSDK_DIR "${CMAKE_CURRENT_LIST_DIR}/../rexglue-sdk" CACHE PATH "ReXGlue SDK source")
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
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
endif()

# Codegen runs before any other target, so without the game not even the tool that extracts it builds.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/default.xex")
  message(STATUS "${PROJECT_NAME}: skipped (no assets/default.xex; extract the game, then configure again)")
  return()
endif()
# The hooks patch code at the addresses of the update.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/default.xexp")
  message(FATAL_ERROR "${PROJECT_NAME}: no assets/default.xexp. The title update is needed, see ../../README.md.")
endif()
rexglue_project(${PROJECT_NAME} OUTPUT_DIR generated/default)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(common OBJECT)
foreach(file hooks affogato frame_rate mouse_look wide_screen)
  target_sources(common PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src/${file}.cpp")
endforeach()
rexglue_setup_host_library(common)
# game.h and the *_sites.h files of the game.
target_include_directories(common PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

if(WIN32)
  add_executable(${PROJECT_NAME} WIN32 src/main.cpp)
else()
  add_executable(${PROJECT_NAME} src/main.cpp)
endif()
rexglue_setup_target(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PRIVATE common)
