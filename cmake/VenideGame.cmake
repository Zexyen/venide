# Reusable per-game target helper built on sp00nznet/ps3recomp.
#
# Each Venide game (acv, acvd) gets its own executable linking the shared
# ps3recomp_runtime library, the toolkit's PPU scaffold compiled against that
# game's ppu_recomp.h, the shared port/common/ layer, and the game's hooks and
# lifted PPU/SPU sources.

function(venide_add_game_target)
    cmake_parse_arguments(VG
        ""
        "TARGET;GAME_ID;TITLE;RECOMP_DIR;SPU_DIR;REQUIRED"
        "HOOK_SOURCES"
        ${ARGN}
    )

    get_filename_component(RECOMP_DIR "${VG_RECOMP_DIR}" ABSOLUTE)
    get_filename_component(SPU_DIR "${VG_SPU_DIR}" ABSOLUTE)

    if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h")
        if(VG_REQUIRED)
            message(FATAL_ERROR
                "${VG_TARGET}: no ppu_recomp.h in ${RECOMP_DIR}.\n"
                "Run: python3 scripts/build_venide.py lift --game ${VG_GAME_ID}")
        endif()
        return()
    endif()

    file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS
        "${RECOMP_DIR}/*.c"
        "${RECOMP_DIR}/*.cpp"
    )
    if(NOT RECOMP_SOURCES)
        message(FATAL_ERROR
            "${VG_TARGET}: ${RECOMP_DIR} has ppu_recomp.h but no lifted .c/.cpp files.")
    endif()
    list(LENGTH RECOMP_SOURCES RECOMP_SOURCE_COUNT)
    message(STATUS "${VG_TARGET}: ${RECOMP_SOURCE_COUNT} lifted PPU source(s) from ${RECOMP_DIR}")

    # HLE NID table: prefer a hand-curated per-game table beside the lift,
    # otherwise generate the canonical every-module table once per target.
    if(EXISTS "${RECOMP_DIR}/ppu_hle_nids.cpp")
        set(HLE_NID_TABLE "${RECOMP_DIR}/ppu_hle_nids.cpp")
    else()
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/${VG_GAME_ID}_ppu_hle_nids.cpp")
        file(GLOB_RECURSE HLE_NID_SOURCES CONFIGURE_DEPENDS
            "${PS3RECOMP_DIR}/libs/*.c")
        set(HLE_NID_SOURCE_LIST "${CMAKE_CURRENT_BINARY_DIR}/${VG_GAME_ID}_hle_nid_sources.txt")
        file(GENERATE OUTPUT "${HLE_NID_SOURCE_LIST}" CONTENT "${HLE_NID_SOURCES}\n")
        add_custom_command(
            OUTPUT "${HLE_NID_TABLE}"
            COMMAND "${Python3_EXECUTABLE}"
                    "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                    --out "${HLE_NID_TABLE}" --all
            DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                    "${PS3RECOMP_DIR}/tools/nid_database.py"
                    ${HLE_NID_SOURCES} "${HLE_NID_SOURCE_LIST}"
            COMMENT "Generating HLE NID table for ${VG_TARGET}"
        )
    endif()

    set(PS3RECOMP_SCAFFOLD
        "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
        "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
        "${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp"
        "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
    )

    set(SPU_SOURCES "")
    if(VENIDE_ENABLE_SPU)
        file(GLOB SPU_LIFTED CONFIGURE_DEPENDS "${SPU_DIR}/*/spu_recomp.c")
        # flashMP3 is lifted from the PS3 firmware, not from the game: a build that is
        # given to others leaves it out, and the SPU interpreter runs the player's own copy.
        option(VENIDE_SPU_FIRMWARE "Build the SPU programs lifted from the PS3 firmware" ON)
        set(SPU_WORKLOADS "${SPU_DIR}/spu_workloads.c")
        if(NOT VENIDE_SPU_FIRMWARE AND EXISTS "${SPU_WORKLOADS}")
            list(FILTER SPU_LIFTED EXCLUDE REGEX "/flashMP3/")
            file(READ "${SPU_WORKLOADS}" workloads)
            string(REGEX REPLACE "[^\n]*flashMP3_spu_recomp_register\\(void\\);\n" "" workloads "${workloads}")
            string(REGEX REPLACE "[^\n]*flashMP3_spu_recomp_register\\(\\);\n[^\n]*\n[^\n]*\n" "" workloads "${workloads}")
            if(workloads MATCHES "flashMP3")
                message(FATAL_ERROR "${VG_TARGET}: could not take flashMP3 out of ${SPU_WORKLOADS}")
            endif()
            set(SPU_WORKLOADS "${CMAKE_BINARY_DIR}/${VG_TARGET}_spu_workloads.c")
            file(WRITE "${SPU_WORKLOADS}" "${workloads}")
        endif()
        if(SPU_LIFTED)
            list(LENGTH SPU_LIFTED SPU_IMAGE_COUNT)
            message(STATUS "${VG_TARGET}: ${SPU_IMAGE_COUNT} lifted SPU image(s)")
            # (the interpreter takes the place of the runtime library's: it runs FMOD's MP3
            # decoder where flashMP3 is left out, too slow without the vector flags below)
            list(APPEND SPU_SOURCES ${SPU_LIFTED}
                 "${PS3RECOMP_DIR}/runtime/spu/spu_interp.c"
                 "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
            foreach(gen IN ITEMS "${SPU_WORKLOADS}" "${SPU_DIR}/jobmods_register.c" "${SPU_DIR}/taskset_policy_bytes.c")
                if(EXISTS "${gen}")
                    list(APPEND SPU_SOURCES "${gen}")
                endif()
            endforeach()
        else()
            message(STATUS "${VG_TARGET}: no lifted SPU images in ${SPU_DIR} (interpreter/HLE fallback)")
        endif()
    endif()

    set(VG_PLATFORM_SOURCES "")
    if(WIN32)
        list(APPEND VG_PLATFORM_SOURCES "${CMAKE_SOURCE_DIR}/port/venide.rc")
    endif()

    add_executable(${VG_TARGET}
        "${CMAKE_SOURCE_DIR}/port/common/venide_runner.cpp"
        "${CMAKE_SOURCE_DIR}/port/common/venide_hle.cpp"
        "${CMAKE_SOURCE_DIR}/port/common/venide_input.cpp"
        "${CMAKE_SOURCE_DIR}/port/common/venide_movie.cpp"
        "${CMAKE_SOURCE_DIR}/port/common/port_extension.cpp"
        ${VG_HOOK_SOURCES}
        ${VG_PLATFORM_SOURCES}
        ${PS3RECOMP_SCAFFOLD}
        ${HLE_NID_TABLE}
        ${RECOMP_SOURCES}
        ${SPU_SOURCES}
    )

    if(SPU_SOURCES)
        set_source_files_properties(${SPU_SOURCES} PROPERTIES
            INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu"
            COMPILE_DEFINITIONS SPU_USE_DISPATCH_MT)
        if(NOT MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            set(VENIDE_SPU_OPT_FLAGS "-O3" "-Wno-unused-label" "-DSPU_LS_NO_DIAG" "-DSPU_LS_USE_STORE" "-DSPU_FAST_CHANNELS")
            if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
                option(VENIDE_SPU_AVX2 "Enable AVX2+FMA SIMD for lifted SPU code on x86_64" ON)
                if(VENIDE_SPU_AVX2)
                    include(CheckCCompilerFlag)
                    check_c_compiler_flag("-mavx2 -mfma" VENIDE_HAS_AVX2_FMA)
                    if(VENIDE_HAS_AVX2_FMA)
                        list(APPEND VENIDE_SPU_OPT_FLAGS "-mavx2" "-mfma" "-DSPU_USE_TLS_RZ" "-DSPU_FLOAT_RZ_ALWAYS" "-DSPU_FLOAT_FAST_RZ")
                        option(VENIDE_SPU_AVX512 "Enable AVX-512VL+VBMI SIMD for lifted SPU code when supported by host CPU" ON)
                        # A cross build cannot run the test: it is told (-DVENIDE_HAS_AVX512_VBMI=1, scripts/release.py).
                        if(VENIDE_SPU_AVX512 AND (NOT CMAKE_CROSSCOMPILING OR DEFINED VENIDE_HAS_AVX512_VBMI))
                            include(CheckCSourceRuns)
                            set(_venide_saved_req_flags "${CMAKE_REQUIRED_FLAGS}")
                            set(CMAKE_REQUIRED_FLAGS "-mavx512f -mavx512vl -mavx512bw -mavx512dq -mavx512vbmi")
                            check_c_source_runs("
                                #include <immintrin.h>
                                int main(void) {
                                    __m128i a = _mm_set1_epi8(1), b = _mm_set1_epi8(2), i = _mm_set1_epi8(16);
                                    __m128i r = _mm_permutex2var_epi8(a, i, b);
                                    return _mm_cvtsi128_si32(r) == 0x02020202 ? 0 : 1;
                                }
                            " VENIDE_HAS_AVX512_VBMI)
                            set(CMAKE_REQUIRED_FLAGS "${_venide_saved_req_flags}")
                            if(VENIDE_HAS_AVX512_VBMI)
                                list(APPEND VENIDE_SPU_OPT_FLAGS "-mavx512f" "-mavx512vl" "-mavx512bw" "-mavx512dq" "-mavx512vbmi")
                            endif()
                        endif()
                    endif()
                endif()
            endif()
            set_source_files_properties(${SPU_SOURCES} PROPERTIES
                COMPILE_OPTIONS "${VENIDE_SPU_OPT_FLAGS}")
        endif()
    endif()

    target_include_directories(${VG_TARGET} PRIVATE
        "${RECOMP_DIR}"
        "${CMAKE_SOURCE_DIR}/port/common"
        "${PS3RECOMP_DIR}/include"
        "${PS3RECOMP_DIR}/runtime/ppu"
        "${PS3RECOMP_DIR}/runtime/spu"
        "${PS3RECOMP_DIR}/runtime/memory"
        "${PS3RECOMP_DIR}/runtime/syscalls"
        "${PS3RECOMP_DIR}/runtime/platform"
        "${PS3RECOMP_DIR}/libs/codec"
        "${PS3RECOMP_DIR}/libs/video"
        "${PS3RECOMP_DIR}/libs/font"
    )

    target_link_libraries(${VG_TARGET} PRIVATE
        ps3recomp_runtime
    )

    set_target_properties(${VG_TARGET} PROPERTIES LINKER_LANGUAGE CXX)

    if(WIN32)
        # (the D3D12 backend names its libraries in a #pragma, which only MSVC's linker reads)
        target_link_libraries(${VG_TARGET} PRIVATE dbghelp user32 gdi32 winmm d3d12 dxgi d3dcompiler)
    elseif(NOT APPLE)
        find_package(SDL2 QUIET)
        if(SDL2_FOUND)
            if(TARGET SDL2::SDL2)
                target_link_libraries(${VG_TARGET} PRIVATE SDL2::SDL2)
            else()
                target_include_directories(${VG_TARGET} PRIVATE ${SDL2_INCLUDE_DIRS})
                target_link_libraries(${VG_TARGET} PRIVATE ${SDL2_LIBRARIES})
            endif()
        endif()
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${VG_TARGET} PRIVATE
            -Wall -Wextra -Wno-unused-parameter
            -fno-strict-aliasing
            -fwrapv
            $<$<NOT:$<CONFIG:Debug,Release,RelWithDebInfo,MinSizeRel>>:-O2>
        )
    elseif(MSVC)
        target_compile_options(${VG_TARGET} PRIVATE
            /W3 /wd4100 /wd4244 /wd4267
            /Zc:__cplusplus
            /experimental:c11atomics
        )
        target_compile_definitions(${VG_TARGET} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()

    if(MSVC)
        set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
            COMPILE_OPTIONS "/w;/bigobj")
    else()
        set(VENIDE_PPU_OPT_FLAGS "-O2" "-w" "-ffp-contract=off" "-DPPU_FAST_FP" "-DPPU_FAST_MM")
        if(VENIDE_HAS_AVX2_FMA)
            list(APPEND VENIDE_PPU_OPT_FLAGS "-mavx2" "-mfma" "-mprefer-vector-width=128")
            if(NOT CMAKE_CROSSCOMPILING OR DEFINED VENIDE_HAS_MOVBE)
                include(CheckCSourceRuns)
                set(_venide_saved_movbe_flags "${CMAKE_REQUIRED_FLAGS}")
                set(CMAKE_REQUIRED_FLAGS "-mmovbe")
                check_c_source_runs("
                    #include <stdint.h>
                    volatile uint32_t x = 0x12345678u;
                    int main(void) { return __builtin_bswap32(x) == 0x78563412u ? 0 : 1; }
                " VENIDE_HAS_MOVBE)
                set(CMAKE_REQUIRED_FLAGS "${_venide_saved_movbe_flags}")
                if(VENIDE_HAS_MOVBE)
                    list(APPEND VENIDE_PPU_OPT_FLAGS "-mmovbe")
                endif()
            endif()
            if(VENIDE_HAS_AVX512_VBMI)
                list(APPEND VENIDE_PPU_OPT_FLAGS "-mavx512f" "-mavx512vl" "-mavx512bw" "-mavx512dq" "-mavx512vbmi")
            endif()
        endif()
        set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
            COMPILE_OPTIONS "${VENIDE_PPU_OPT_FLAGS}")
    endif()

    port_apply_extensions(${VG_TARGET})
    install(TARGETS ${VG_TARGET} RUNTIME DESTINATION bin)

    if(APPLE)
        enable_language(OBJC)
        add_executable(${VG_TARGET}_window "${PS3RECOMP_DIR}/tools/host_window/host_window.m")
        target_include_directories(${VG_TARGET}_window PRIVATE "${PS3RECOMP_DIR}/libs/video")
        target_compile_definitions(${VG_TARGET}_window PRIVATE HOST_WINDOW_TITLE="${VG_TITLE}")
        target_compile_options(${VG_TARGET}_window PRIVATE -fobjc-arc -Wall -Wextra -Wno-unused-parameter)
        target_link_libraries(${VG_TARGET}_window PRIVATE
            "-framework AppKit" "-framework Metal" "-framework QuartzCore" "-framework IOSurface")
        install(TARGETS ${VG_TARGET}_window RUNTIME DESTINATION bin)
    endif()
endfunction()
