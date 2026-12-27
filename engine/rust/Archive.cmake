# Shared by the engine and the standalone toolchain. UHEXEN2_TOP is set by the caller.
find_program(CARGO_EXECUTABLE cargo HINTS "$ENV{CARGO_HOME}/bin")
if(NOT CARGO_EXECUTABLE)
    message(FATAL_ERROR
        "cargo was not found.  Rust is required to build Hexenwail: "
        "use `nix develop`, install a toolchain with rustup, or pass "
        "-DCARGO_EXECUTABLE=/path/to/cargo.")
endif()

# The archive must be built for the same target as the C it is linked into.
# Native builds use cargo's host default.  The cross targets this tree builds
# are derived from the C toolchain so no recipe has to spell them; anything
# else has to name its triple.  The triple's Rust target must be installed:
# `rustup target add <triple>`, or a toolchain that ships it (see flake.nix).
set(RUST_TARGET "" CACHE STRING
    "Rust target triple for the engine archive (empty: derived from the C toolchain)")
set(RUST_ENGINE_TARGET "${RUST_TARGET}")
if(NOT RUST_ENGINE_TARGET)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        set(_rust_arch x86_64)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i.86|x86)$")
        set(_rust_arch i686)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        set(_rust_arch aarch64)
    else()
        set(_rust_arch "${CMAKE_SYSTEM_PROCESSOR}")
    endif()

    if((MINGW OR MSVC) AND NOT EMSCRIPTEN AND NOT _rust_arch)
        message(FATAL_ERROR
            "CMAKE_SYSTEM_PROCESSOR is empty, so the Rust target triple for "
            "this Windows build cannot be derived.  Set it in the toolchain "
            "file, or pass -DRUST_TARGET=<arch>-pc-windows-gnu (or -msvc).")
    endif()

    if(EMSCRIPTEN)
        set(RUST_ENGINE_TARGET wasm32-unknown-emscripten)
    elseif(MINGW)
        # Native MSYS2 as much as the Linux cross build: rustup's Windows
        # default is the MSVC ABI, which is not what MinGW links.
        set(RUST_ENGINE_TARGET ${_rust_arch}-pc-windows-gnu)
    elseif(MSVC)
        set(RUST_ENGINE_TARGET ${_rust_arch}-pc-windows-msvc)
    elseif(CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR
            "Cross-compiling for ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}: "
            "pass -DRUST_TARGET=<rust triple> so the Rust engine archive is "
            "built for the same target as the C.")
    endif()
endif()

set(RUST_ENGINE_RS_DIR ${UHEXEN2_TOP}/engine/rust)
if(RUST_ENGINE_TARGET)
    set(_rust_target_args --target ${RUST_ENGINE_TARGET})
    message(STATUS "Rust engine archives: ${RUST_ENGINE_TARGET}")
else()
    set(_rust_target_args)
    message(STATUS "Rust engine archives: host target")
endif()
# Emscripten otherwise internalizes exported data before wasm-ld sees
# references from other objects. Keep it through rustc; wasm-ld still GCs
# unreachable sections in the final link.
if(RUST_ENGINE_TARGET STREQUAL "wasm32-unknown-emscripten")
    set(_rust_export_env CARGO_TARGET_WASM32_UNKNOWN_EMSCRIPTEN_RUSTFLAGS=-Clink-dead-code=yes)
endif()
if(RUST_ENGINE_TARGET MATCHES "msvc$")
    set(_rust_lib_name engine_rs.lib)
else()
    set(_rust_lib_name libengine_rs.a)
endif()

# Globbed so a new port's module is a dependency without anyone remembering
# to list it here; CONFIGURE_DEPENDS re-runs the glob when a file appears.
# Not GLOB_RECURSE: that would also descend into the harness crates' target/
# directories and depend on cargo's own generated files.
file(GLOB RUST_ENGINE_RS_SOURCES CONFIGURE_DEPENDS
    ${RUST_ENGINE_RS_DIR}/src/*.rs
    ${RUST_ENGINE_RS_DIR}/src/*/*.rs
    ${RUST_ENGINE_RS_DIR}/*/src/*.rs)

# --offline is deliberate. Each variant has an isolated Cargo target dir: a
# parallel build cannot overwrite another variant's libengine_rs.a (nor race
# Cargo's fingerprint/lock). Native and cross builds still use the C target's
# triple. No --all-features: target-only symbols must stay out of other bins.
function(engine_rs_archive variant)
    set(_rust_target_dir ${CMAKE_BINARY_DIR}/rust/target-${variant})
    set(_rust_lib ${CMAKE_BINARY_DIR}/rust/${variant}/${_rust_lib_name})
    if(RUST_ENGINE_TARGET)
        set(_rust_out_dir ${_rust_target_dir}/${RUST_ENGINE_TARGET}/release)
    else()
        set(_rust_out_dir ${_rust_target_dir}/release)
    endif()
    string(JOIN "," _rust_features ${ARGN})
    add_custom_command(
        OUTPUT ${_rust_lib}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/rust/${variant}
        COMMAND ${CMAKE_COMMAND} -E env
                CARGO_HOME=${CMAKE_BINARY_DIR}/rust/cargo-home
                ${_rust_export_env}
                CARGO_TARGET_DIR=${_rust_target_dir}
                ${CARGO_EXECUTABLE} build --release --offline
                --manifest-path ${RUST_ENGINE_RS_DIR}/Cargo.toml
                ${_rust_target_args}
                --no-default-features --features ${_rust_features}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${_rust_out_dir}/${_rust_lib_name} ${_rust_lib}
        DEPENDS ${RUST_ENGINE_RS_DIR}/Cargo.toml
                ${RUST_ENGINE_RS_DIR}/Cargo.lock
                ${RUST_ENGINE_RS_DIR}/build.rs
                ${RUST_ENGINE_RS_SOURCES}
                ${UHEXEN2_TOP}/engine/hexenworld/shared/hufffreq.h
                ${UHEXEN2_TOP}/engine/h2shared/conchars_yellow.h
                ${UHEXEN2_TOP}/engine/h2shared/sincos.h
        COMMENT "Building Rust engine archive (${variant}: ${_rust_features})"
        VERBATIM)
    add_custom_target(engine_rs_${variant} DEPENDS ${_rust_lib})
    set(_rust_lib ${_rust_lib} PARENT_SCOPE)
    set(_rust_features ${_rust_features} PARENT_SCOPE)
endfunction()
