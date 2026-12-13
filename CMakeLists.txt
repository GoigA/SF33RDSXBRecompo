cmake_minimum_required(VERSION 3.20)
project(SF33RDSXBRecompo C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Werror)
# The same arithmetic on every target: char is signed (as on x86, not as
# on arm64), and no multiply and add is fused into one rounding (clang
# fuses them on arm64), so the game's floats come out the same.
add_compile_options(-fsigned-char -ffp-contract=off)
if(ANDROID)
    # one .data and .bss per file (not the NDK's section per variable), so
    # the port's can be renamed out of the game's state (cmake/decomp.cmake)
    add_compile_options(-fno-data-sections)
endif()
add_compile_definitions(_GNU_SOURCE)

option(SF_USE_MIMALLOC "Use mimalloc for sf_alloc" OFF)
option(SF_TESTS_ONLY "Build only sf_import, portable unit tests, and fuzzers" OFF)
option(SF_SANITIZERS "Enable ASan and UBSan" OFF)
option(SF_BUILD_FUZZERS "Build libFuzzer targets" OFF)

if(NOT SF_TESTS_ONLY)
    find_package(SDL3 REQUIRED)
    find_package(OpenAL REQUIRED)
    find_package(Vulkan REQUIRED)
    if(NOT ANDROID)
        find_package(OpenGL REQUIRED)
    endif()
    find_package(ZLIB REQUIRED)
    find_package(PkgConfig REQUIRED)
    if(ANDROID)
        # android/build-deps.sh's static libarchive and liblzma, in SF_ANDROID_PREFIX
        set(SF_ANDROID_PREFIX "" CACHE PATH "android/build-deps.sh's prefix")
        add_library(PkgConfig::LIBARCHIVE INTERFACE IMPORTED)
        set_target_properties(PkgConfig::LIBARCHIVE PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${SF_ANDROID_PREFIX}/include"
            INTERFACE_LINK_LIBRARIES "${SF_ANDROID_PREFIX}/lib/libarchive.a;${SF_ANDROID_PREFIX}/lib/liblzma.a;ZLIB::ZLIB")
        set(LIBARCHIVE_FOUND TRUE)
    else()
        pkg_check_modules(LIBARCHIVE IMPORTED_TARGET libarchive)
    endif()

    # Shaders: GLSL compiled to SPIR-V at build time and kept as C arrays.
    find_program(GLSLC glslc REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(SF_GEN "${CMAKE_BINARY_DIR}/gen")
    set(SF_SHADER_HEADERS "")
    foreach(sh scene.vert scene.frag show.vert show.frag copy.frag ui.vert ui.frag)
        string(REPLACE "." "_" n "${sh}")
        add_custom_command(OUTPUT "${SF_GEN}/render/${n}_spv.h"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${SF_GEN}/render"
            COMMAND ${GLSLC} --target-env=vulkan1.0 -O "${CMAKE_SOURCE_DIR}/shaders/${sh}" -o "${SF_GEN}/render/${n}.spv"
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/spv2h.py" "${SF_GEN}/render/${n}.spv"
                "${SF_GEN}/render/${n}_spv.h" "sf_${n}_spv"
            DEPENDS "${CMAKE_SOURCE_DIR}/shaders/${sh}" "${CMAKE_SOURCE_DIR}/tools/spv2h.py"
            COMMENT "Shader ${sh}")
        list(APPEND SF_SHADER_HEADERS "${SF_GEN}/render/${n}_spv.h")
    endforeach()
    # the scene shader again with one texture bound per batch, for a GPU that
    # cannot index an array of textures (src/render/scene.c)
    add_custom_command(OUTPUT "${SF_GEN}/render/scene1_frag_spv.h"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${SF_GEN}/render"
        COMMAND ${GLSLC} --target-env=vulkan1.0 -O -DSF_ONE_TEX "${CMAKE_SOURCE_DIR}/shaders/scene.frag"
            -o "${SF_GEN}/render/scene1_frag.spv"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/spv2h.py" "${SF_GEN}/render/scene1_frag.spv"
            "${SF_GEN}/render/scene1_frag_spv.h" "sf_scene1_frag_spv"
        DEPENDS "${CMAKE_SOURCE_DIR}/shaders/scene.frag" "${CMAKE_SOURCE_DIR}/tools/spv2h.py"
        COMMENT "Shader scene.frag (one texture)")
    list(APPEND SF_SHADER_HEADERS "${SF_GEN}/render/scene1_frag_spv.h")

    if(ANDROID)
        set(SF_GL_SOURCES src/render/gl_none.c)
    else()
        set(SF_GL_SOURCES src/render/gl.c src/render/glscene.c)
    endif()
    add_library(sf_render STATIC
        src/render/renderer.c
        src/render/vulkan.c
        ${SF_GL_SOURCES}
        src/render/scene.c
        ${SF_SHADER_HEADERS}
    )
    target_include_directories(sf_render PUBLIC src "${SF_GEN}")
    target_link_libraries(sf_render PUBLIC SDL3::SDL3 Vulkan::Vulkan)
    if(ANDROID)
        target_compile_definitions(sf_render PUBLIC SF_NO_GL)
    else()
        target_link_libraries(sf_render PUBLIC OpenGL::GL)
    endif()
else()
    find_package(ZLIB QUIET)
    if(NOT ANDROID AND (NOT WIN32 OR SF_WIN_SYSROOT))
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(LIBARCHIVE IMPORTED_TARGET libarchive)
        endif()
    endif()
endif()

add_library(sf_import STATIC
    src/iso/xdvdfs.c
    src/iso/archive.c
    src/iso/afs.c
    src/iso/extract.c
    src/iso/xbe.c
    src/host/compat.c
)
target_include_directories(sf_import PUBLIC src)
if(LIBARCHIVE_FOUND)
    target_compile_definitions(sf_import PUBLIC SF_HAVE_LIBARCHIVE)
    target_link_libraries(sf_import PUBLIC PkgConfig::LIBARCHIVE)
endif()

set(_sf_san_targets sf_import)
if(TARGET sf_render)
    list(APPEND _sf_san_targets sf_render)
endif()

if(NOT ANDROID)
    enable_testing()

    add_executable(test_iso_portable tests/test_iso_portable.c)
    target_include_directories(test_iso_portable PRIVATE src)
    target_link_libraries(test_iso_portable PRIVATE sf_import)
    add_test(NAME iso_portable COMMAND test_iso_portable)

    add_executable(test_history tests/test_history.c src/port/history.c)
    target_include_directories(test_history PRIVATE src)
    add_test(NAME history COMMAND test_history)

    add_executable(test_net_wire tests/test_net_wire.c src/port/net_wire.c)
    target_include_directories(test_net_wire PRIVATE src)
    add_test(NAME net_wire COMMAND test_net_wire)

    add_executable(test_relay_wire tests/test_relay_wire.c src/port/relay_wire.c)
    target_include_directories(test_relay_wire PRIVATE src)
    add_test(NAME relay_wire COMMAND test_relay_wire)

    add_executable(sf33-relay server/sf33_relay.c src/port/relay_wire.c src/port/net_wire.c)
    target_include_directories(sf33-relay PRIVATE src)
    if(WIN32)
        target_link_libraries(sf33-relay PRIVATE ws2_32)
    endif()

    add_executable(test_touch tests/test_touch.c src/port/touch.c)
    target_include_directories(test_touch PRIVATE src)
    target_compile_definitions(test_touch PRIVATE SF_TOUCH_PURE_TEST)
    if(NOT MSVC)
        target_link_libraries(test_touch PRIVATE m)
    endif()
    add_test(NAME touch COMMAND test_touch)

    add_executable(test_hud tests/test_hud.c src/port/hud.c)
    target_include_directories(test_hud PRIVATE src)
    target_compile_definitions(test_hud PRIVATE SF_HUD_PURE_TEST)
    add_test(NAME hud COMMAND test_hud)

    list(APPEND _sf_san_targets test_iso_portable test_history test_net_wire test_relay_wire sf33-relay test_touch test_hud)
endif()

# The POSIX-only tests spawn tools or write POSIX temp paths; Windows and Android leave them out.
if(NOT WIN32 AND NOT ANDROID)
    if(LIBARCHIVE_FOUND)
        add_executable(test_import tests/test_import.c)
        target_include_directories(test_import PRIVATE src)
        target_link_libraries(test_import PRIVATE sf_import)
        target_compile_definitions(test_import PRIVATE SF_SHADER_TOOL="${CMAKE_SOURCE_DIR}/tools/spirv.py")
        add_test(NAME import COMMAND test_import)
        list(APPEND _sf_san_targets test_import)
    endif()

    if(NOT SF_TESTS_ONLY)
        add_executable(test_shaders tests/test_shaders.c src/render/nv2a.c)
        target_include_directories(test_shaders PRIVATE src)
        target_link_libraries(test_shaders PRIVATE SDL3::SDL3 Vulkan::Vulkan OpenGL::GL)
        target_compile_definitions(test_shaders PRIVATE SF_SHADER_TOOL="${CMAKE_SOURCE_DIR}/tools/spirv.py")
        add_test(NAME shaders COMMAND test_shaders)
        list(APPEND _sf_san_targets test_shaders)
    endif()

    add_executable(test_frame tests/test_frame.c src/game/task.c src/game/memman.c src/game/opening.c src/mem/heap.c)
    target_include_directories(test_frame PRIVATE src)
    add_test(NAME frame COMMAND test_frame)
    list(APPEND _sf_san_targets test_frame)

    if(ZLIB_FOUND)
        add_executable(test_picture tests/test_picture.c src/game/fs.c src/game/ppg.c src/game/title.c src/game/pieces.c src/mem/heap.c)
        target_include_directories(test_picture PRIVATE src)
        target_link_libraries(test_picture PRIVATE ZLIB::ZLIB)
        add_test(NAME picture COMMAND test_picture)
        list(APPEND _sf_san_targets test_picture)
    endif()

    add_executable(test_adx tests/test_adx.c src/game/adx.c src/game/aix.c src/game/fs.c src/game/xwb.c src/game/tracks.c src/mem/heap.c)
    target_include_directories(test_adx PRIVATE src)
    target_link_libraries(test_adx PRIVATE m)
    add_test(NAME adx COMMAND test_adx)
    list(APPEND _sf_san_targets test_adx)

    add_executable(test_relay_server tests/test_relay_server.c src/port/relay_wire.c)
    target_include_directories(test_relay_server PRIVATE src)
    target_compile_definitions(test_relay_server PRIVATE SF_RELAY_BIN="$<TARGET_FILE:sf33-relay>")
    add_dependencies(test_relay_server sf33-relay)
    add_test(NAME relay_server COMMAND test_relay_server)
    list(APPEND _sf_san_targets test_relay_server)
endif()

if(NOT SF_TESTS_ONLY)
    include(cmake/decomp.cmake)
    foreach(_t sf_port sf_gfx sf33rdsxb_game test_scene test_store test_lobby)
        if(TARGET ${_t})
            list(APPEND _sf_san_targets ${_t})
        endif()
    endforeach()
endif()

if(SF_BUILD_FUZZERS AND NOT MSVC AND NOT ANDROID)
    add_executable(fuzz_xdvdfs tests/fuzz/fuzz_xdvdfs.c)
    target_include_directories(fuzz_xdvdfs PRIVATE src)
    target_link_libraries(fuzz_xdvdfs PRIVATE sf_import)

    add_executable(fuzz_afs tests/fuzz/fuzz_afs.c)
    target_include_directories(fuzz_afs PRIVATE src)
    target_link_libraries(fuzz_afs PRIVATE sf_import)

    add_executable(fuzz_xbe tests/fuzz/fuzz_xbe.c)
    target_include_directories(fuzz_xbe PRIVATE src)
    target_link_libraries(fuzz_xbe PRIVATE sf_import)

    add_executable(fuzz_net_wire tests/fuzz/fuzz_net_wire.c src/port/net_wire.c)
    target_include_directories(fuzz_net_wire PRIVATE src)

    add_executable(fuzz_relay_wire tests/fuzz/fuzz_relay_wire.c src/port/relay_wire.c)
    target_include_directories(fuzz_relay_wire PRIVATE src)

    foreach(_f fuzz_xdvdfs fuzz_afs fuzz_xbe fuzz_net_wire fuzz_relay_wire)
        target_compile_options(${_f} PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
        target_link_options(${_f} PRIVATE -fsanitize=fuzzer,address,undefined)
    endforeach()

    if(NOT SF_SANITIZERS)
        target_compile_options(sf_import PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
        target_link_options(sf_import INTERFACE -fsanitize=address,undefined)
    endif()
endif()

if(SF_SANITIZERS AND NOT MSVC AND NOT ANDROID)
    foreach(_t IN LISTS _sf_san_targets)
        get_target_property(_type ${_t} TYPE)
        if(_t STREQUAL "sf_import" AND SF_BUILD_FUZZERS)
            target_compile_options(${_t} PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
        else()
            target_compile_options(${_t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        endif()
        if(_type STREQUAL "STATIC_LIBRARY")
            target_link_options(${_t} INTERFACE -fsanitize=address,undefined)
        else()
            target_link_options(${_t} PRIVATE -fsanitize=address,undefined)
        endif()
    endforeach()
endif()
