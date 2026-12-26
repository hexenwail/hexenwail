# CMake build for the Hexen II map/model toolchain.
#
# Cargo builds the map/model programs; per-directory Makefiles select
# individual executables from the same crate.
#
# Works both standalone (`cmake -S utils -B build`) and as a subdirectory of the
# repo-root superproject (`cmake -S . -DBUILD_UTILS=ON`).

cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(uhexen2-utils LANGUAGES C)
endif()

set(UTILS_TOP ${CMAKE_CURRENT_SOURCE_DIR})
set(UHEXEN2_TOP ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(UHEXEN2_SHARED ${UHEXEN2_TOP}/common)
set(OSLIBS ${UHEXEN2_TOP}/oslibs)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

#============================================================================
# Common flags
#============================================================================
# The Makefiles all use "-Wall -O2 -DNDEBUG=1" (or -g for DEBUG=1), and add
# -march=i586 only on 32-bit x86, which is not a target here.
set(UTIL_C_FLAGS -Wall)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    list(APPEND UTIL_C_FLAGS -g)
else()
    list(APPEND UTIL_C_FLAGS -O2)
    set(UTIL_C_DEFS NDEBUG=1)
endif()

if(WIN32)
    list(APPEND UTIL_C_DEFS WIN32_LEAN_AND_MEAN)
endif()

# The remaining C front ends share the engine utility ABI.
include(${UHEXEN2_TOP}/engine/rust/Archive.cmake)
engine_rs_archive(tools tools)

# Rust calls back into the platform stdio and variadic error ABI. Link these
# objects directly, independent of the static archive extraction order.
add_library(utils_abi OBJECT common/cmdlib.c common/util_io.c ${UHEXEN2_SHARED}/qsnprint.c)
target_compile_options(utils_abi PRIVATE ${UTIL_C_FLAGS})
target_compile_definitions(utils_abi PRIVATE ${UTIL_C_DEFS})
target_include_directories(utils_abi PRIVATE common ${UHEXEN2_SHARED})
if(WIN32)
    target_include_directories(utils_abi PRIVATE ${OSLIBS}/windows/misc/include)
endif()

function(add_util_tool target subdir)
    cmake_parse_arguments(T "" "" "SOURCES" ${ARGN})
    list(TRANSFORM T_SOURCES PREPEND ${UTILS_TOP}/${subdir}/)
    add_executable(${target} ${T_SOURCES})
    add_dependencies(${target} engine_rs_tools)
    target_link_libraries(${target} PRIVATE utils_abi ${_rust_lib})
    target_compile_options(${target} PRIVATE ${UTIL_C_FLAGS})
    target_compile_definitions(${target} PRIVATE ${UTIL_C_DEFS})
    target_include_directories(${target} PRIVATE ${subdir} common ${UHEXEN2_SHARED})
    if(WIN32)
        target_link_options(${target} PRIVATE -mconsole)
        target_include_directories(${target} PRIVATE ${OSLIBS}/windows/misc/include)
    else()
        target_link_libraries(${target} PRIVATE m)
    endif()
    install(TARGETS ${target} RUNTIME DESTINATION bin)
endfunction()

# hcc -- the HexenC compiler.  No -ffast-math: it constant-folds the float
# literals that end up in progs.dat, and the Makefile withholds it too.
add_util_tool(hcc hcc SOURCES
    expr.c hcc.c pr_comp.c pr_lex.c stmt.c)

# dhcc -- Eric Hobbs' progs.dat decompiler.  Its hcc.c/pr_comp.c/pr_lex.c are
# forks of hcc's, not the same files; likewise no -ffast-math.
add_util_tool(dhcc dcc SOURCES
    dcc.c hcc.c pr_comp.c pr_lex.c)

# Standalone tools use std; the engine and compiler ABI archive stays no_std.
set(tool_dir ${UTILS_TOP}/rust)
set(tool_target_dir ${CMAKE_BINARY_DIR}/rust/standalone)
set(tool_profile release)
set(tool_flags --release)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(tool_profile debug)
    set(tool_flags)
endif()
set(tool_env CARGO_HOME=${CMAKE_BINARY_DIR}/rust/cargo-home)
if(CMAKE_CROSSCOMPILING AND MINGW)
    string(TOUPPER "${RUST_ENGINE_TARGET}" triple)
    string(REPLACE "-" "_" triple "${triple}")
    list(APPEND tool_env CARGO_TARGET_${triple}_LINKER=${CMAKE_C_COMPILER})
endif()
file(GLOB_RECURSE tool_sources CONFIGURE_DEPENDS ${tool_dir}/src/*.rs)
set(standalone_tools bspinfo paklist pakx bsp2wal lmp2pcx vis qfiles bsp2map light jsh2colour mapsearch genmodel qbsp)
foreach(tool IN LISTS standalone_tools)
    list(APPEND tool_flags --bin ${tool})
    set(binary ${tool}${CMAKE_EXECUTABLE_SUFFIX})
    set(output ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${binary})
    list(APPEND tool_outputs ${output})
    list(APPEND tool_copy COMMAND ${CMAKE_COMMAND} -E copy
        ${tool_target_dir}/${RUST_ENGINE_TARGET}/${tool_profile}/${binary} ${output})
    install(PROGRAMS ${output} DESTINATION bin)
endforeach()
add_custom_command(OUTPUT ${tool_outputs}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    COMMAND ${CMAKE_COMMAND} -E env ${tool_env} ${CARGO_EXECUTABLE} build
        --offline --locked --manifest-path ${tool_dir}/Cargo.toml
        --target-dir ${tool_target_dir} ${_rust_target_args} ${tool_flags}
    ${tool_copy}
    DEPENDS ${tool_sources} ${tool_dir}/Cargo.toml ${tool_dir}/Cargo.lock
            ${UTILS_TOP}/texutils/palette/palette.lmp
            ${UTILS_TOP}/jsh2color/data_unix/default.def
    VERBATIM)
add_custom_target(standalone ALL DEPENDS ${tool_outputs})
foreach(tool IN LISTS standalone_tools)
    add_custom_target(${tool} DEPENDS standalone)
endforeach()

# Not built here, on purpose:
#   texutils/palette/  -- palette/colormap data plus GIMP and Paint Shop Pro
#                         helpers.  No C sources, no Makefile, nothing to build.
#   qbsp/entmap.c      -- present in the tree but absent from qbsp/Makefile's
#                         object list; it is not part of qbsp and defines its
#                         own main().
#   progs_dump.c       -- a loose file at the top of utils/, referenced by no
#                         Makefile and no build script.

message(STATUS "uhexen2 utils: hcc dhcc qbsp light vis jsh2colour bsp2map bspinfo "
               "genmodel mapsearch qfiles pakx paklist bsp2wal lmp2pcx")
