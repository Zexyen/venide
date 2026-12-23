cmake_minimum_required(VERSION 3.20)
project(venide
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "Venide -- Native PC static recompilation of Armored Core V & Verdict Day"
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED ENV{CMAKE_GENERATOR})
    message(STATUS "Tip: use -G Ninja for faster builds")
endif()

# ---------------------------------------------------------------------------
# Engine (sp00nznet/ps3recomp)
# ---------------------------------------------------------------------------
set(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/engine" CACHE PATH
    "Path to the ps3recomp toolkit checkout")
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)

if(NOT EXISTS "${PS3RECOMP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "ps3recomp not found at ${PS3RECOMP_DIR}.\n"
        "Run: git submodule update --init --recursive")
endif()

message(STATUS "ps3recomp SDK: ${PS3RECOMP_DIR}")

# Vulkan renders the games on Windows as on Linux; the engine's own default there is D3D12.
if(WIN32)
    option(PS3RECOMP_RSX_VULKAN "Build the Vulkan RSX backend" ON)
endif()

# The games' movies are MPEG-2, decoded by FFmpeg (loaded at run time).
find_path(PS3RECOMP_FFMPEG_INCLUDE_DIR libavcodec/avcodec.h)
if(PS3RECOMP_FFMPEG_INCLUDE_DIR)
    option(PS3RECOMP_FFMPEG_RUNTIME "Decode media through FFmpeg loaded at run time" ON)
else()
    message(STATUS "No FFmpeg headers: the in-game movies will not play")
endif()

# Build the ps3recomp runtime once and link it into each enabled game target.
add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk"
                 EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# Game selection
# ---------------------------------------------------------------------------
# VENIDE_GAMES controls which game executables are configured:
#   auto (default) -- enable every game whose games/<id>/recompiled/ppu_recomp.h exists
#   acv            -- require & build venide-acv (Armored Core V, BLUS30516)
#   acvd           -- require & build venide-acvd (Armored Core: Verdict Day, BLUS31194)
#   both           -- require & build both venide-acv and venide-acvd
#   none           -- launcher + runtime only
set(VENIDE_GAMES "auto" CACHE STRING
    "Which games to build: auto, acv, acvd, both, or none")
set_property(CACHE VENIDE_GAMES PROPERTY STRINGS auto acv acvd both none)

option(VENIDE_ENABLE_SPU "Compile and register lifted SPU images when present" ON)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PortExtensions.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/VenideGame.cmake")

# ---------------------------------------------------------------------------
# Unified launcher (`venide`)
# ---------------------------------------------------------------------------
set(VENIDE_LAUNCHER_SOURCES
    port/launcher/venide_main.cpp
)
if(WIN32)
    list(APPEND VENIDE_LAUNCHER_SOURCES port/venide.rc)
endif()
add_executable(venide
    ${VENIDE_LAUNCHER_SOURCES}
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(venide PRIVATE -Wall -Wextra -Wno-unused-parameter)
elseif(MSVC)
    target_compile_options(venide PRIVATE /W3)
endif()
install(TARGETS venide RUNTIME DESTINATION bin)

# ---------------------------------------------------------------------------
# Per-game executables (`venide-acv`, `venide-acvd`)
# ---------------------------------------------------------------------------
set(_want_acv FALSE)
set(_want_acvd FALSE)
set(_require_acv FALSE)
set(_require_acvd FALSE)

if(VENIDE_GAMES STREQUAL "auto")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/games/acv/recompiled/ppu_recomp.h")
        set(_want_acv TRUE)
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/games/acvd/recompiled/ppu_recomp.h")
        set(_want_acvd TRUE)
    endif()
elseif(VENIDE_GAMES STREQUAL "acv")
    set(_want_acv TRUE)
    set(_require_acv TRUE)
elseif(VENIDE_GAMES STREQUAL "acvd")
    set(_want_acvd TRUE)
    set(_require_acvd TRUE)
elseif(VENIDE_GAMES STREQUAL "both")
    set(_want_acv TRUE)
    set(_want_acvd TRUE)
    set(_require_acv TRUE)
    set(_require_acvd TRUE)
elseif(VENIDE_GAMES STREQUAL "none")
    message(STATUS "VENIDE_GAMES=none: building launcher only")
else()
    message(FATAL_ERROR "Unknown VENIDE_GAMES='${VENIDE_GAMES}' (expected auto, acv, acvd, both, none)")
endif()

if(_want_acv)
    venide_add_game_target(
        TARGET       venide-acv
        GAME_ID      acv
        TITLE        "Armored Core V"
        RECOMP_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/games/acv/recompiled"
        SPU_DIR      "${CMAKE_CURRENT_SOURCE_DIR}/games/acv/spu"
        HOOK_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/port/acv/acv_hooks.cpp"
        REQUIRED     ${_require_acv}
    )
else()
    message(STATUS "venide-acv:  skipped (no games/acv/recompiled/ppu_recomp.h; run scripts/build_venide.py lift --game acv)")
endif()

if(_want_acvd)
    venide_add_game_target(
        TARGET       venide-acvd
        GAME_ID      acvd
        TITLE        "Armored Core: Verdict Day"
        RECOMP_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/games/acvd/recompiled"
        SPU_DIR      "${CMAKE_CURRENT_SOURCE_DIR}/games/acvd/spu"
        HOOK_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/port/acvd/acvd_hooks.cpp"
        REQUIRED     ${_require_acvd}
    )
else()
    message(STATUS "venide-acvd: skipped (no games/acvd/recompiled/ppu_recomp.h; run scripts/build_venide.py lift --game acvd)")
endif()
