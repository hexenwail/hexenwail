# CMake build for the Hexen II map/model toolchain.
#
# Cargo builds every executable; per-directory Makefiles select
# individual executables from the same crate.
#
# Works both standalone (`cmake -S utils -B build`) and as a subdirectory of the
# repo-root superproject (`cmake -S . -DBUILD_UTILS=ON`).

cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(uhexen2-utils LANGUAGES NONE)
endif()

set(UTILS_TOP ${CMAKE_CURRENT_SOURCE_DIR})
set(UHEXEN2_TOP ${CMAKE_CURRENT_SOURCE_DIR}/..)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Reuse the engine’s Cargo discovery and target triple, not its no_std archive.
include(${UHEXEN2_TOP}/engine/rust/Archive.cmake)
set(tool_dir ${UTILS_TOP}/rust)
set(tool_target_dir ${CMAKE_BINARY_DIR}/rust/standalone)
set(tool_profile release)
set(tool_flags --release)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(tool_profile debug)
    set(tool_flags)
endif()
set(tool_env CARGO_HOME=${CMAKE_BINARY_DIR}/rust/cargo-home)
if(WIN32)
    set(CMAKE_EXECUTABLE_SUFFIX .exe)
endif()
if(CMAKE_CROSSCOMPILING AND WIN32 AND CMAKE_C_COMPILER)
    string(TOUPPER "${RUST_ENGINE_TARGET}" triple)
    string(REPLACE "-" "_" triple "${triple}")
    list(APPEND tool_env CARGO_TARGET_${triple}_LINKER=${CMAKE_C_COMPILER})
endif()
file(GLOB_RECURSE tool_sources CONFIGURE_DEPENDS ${tool_dir}/src/*.rs)
if(NOT HW_UTILS_ONLY)
    set(standalone_tools
        hcc dhcc qbsp light vis jsh2colour bsp2map bspinfo genmodel mapsearch
        qfiles pakx paklist bsp2wal lmp2pcx)
endif()
if(HW_UTILS_ONLY OR BUILD_UTILS)
    list(APPEND standalone_tools hwmaster hwmquery hwrcon hwterm)
endif()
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
#   progs_dump         -- developer diagnostic, not an installed utility.
#                         From utils/rust: cargo run --example progs_dump -- progs.dat

message(STATUS "uhexen2 utils: ${standalone_tools}")
