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

# Each variant has an isolated Cargo target dir: a
# parallel build cannot overwrite another variant's libengine_rs.a (nor race
# Cargo's fingerprint/lock). Native and cross builds still use the C target's
# triple. No --all-features: target-only symbols must stay out of other bins.
function(engine_rs_archive variant)
    string(JOIN "," _rust_features ${ARGN})
    set(_rust_features ${_rust_features} PARENT_SCOPE)
    set(_config "${CMAKE_SYSTEM_NAME}|${CMAKE_SYSTEM_PROCESSOR}|${CMAKE_SIZEOF_VOID_P}|${RUST_ENGINE_TARGET}|${_rust_features}")
    if(RUST_ARCHIVE_DIR)
        set(_rust_lib ${RUST_ARCHIVE_DIR}/${variant}/${_rust_lib_name})
        file(READ "${_rust_lib}.config" _built_config)
        if(NOT _built_config STREQUAL _config)
            message(FATAL_ERROR "Incompatible Rust archive ${_rust_lib}: expected ${_config}, got ${_built_config}")
        endif()
        add_custom_target(engine_rs_${variant} DEPENDS ${_rust_lib})
        set(_rust_lib ${_rust_lib} PARENT_SCOPE)
        return()
    endif()
    set(_rust_target_dir ${CMAKE_BINARY_DIR}/rust/target-${variant})
    set(_rust_lib ${CMAKE_BINARY_DIR}/rust/${variant}/${_rust_lib_name})
    if(RUST_ARCHIVE_ONLY)
        file(WRITE "${_rust_lib}.config" "${_config}")
    endif()
    if(RUST_ENGINE_TARGET)
        set(_rust_out_dir ${_rust_target_dir}/${RUST_ENGINE_TARGET}/release)
    else()
        set(_rust_out_dir ${_rust_target_dir}/release)
    endif()
    set(_cargo_config --offline)
    set(_manifest ${RUST_ENGINE_RS_DIR}/Cargo.toml)
    set(_archive_name ${_rust_lib_name})
    set(_cargo_features ${_rust_features})
    if("audio_runtime" IN_LIST ARGN)
        if("ffmpeg" IN_LIST ARGN)
            set(_av_env "HW_FFMPEG_BINDINGS=${FFMPEG_BINDINGS}")
            set(_av_dep ${FFMPEG_BINDINGS})
        endif()
        # The audio crate is the final staticlib. Cargo forwards engine-rs/*
        # to its path dependency and supplies std exactly once.
        set(_manifest ${RUST_ENGINE_RS_DIR}/audio/Cargo.toml)
        set(_audio_deps ${_manifest} ${RUST_ENGINE_RS_DIR}/audio/Cargo.lock)
        string(REPLACE engine_rs engine_audio _archive_name ${_rust_lib_name})
        set(_features)
        foreach(_feature IN LISTS ARGN)
            if(_feature IN_LIST RUST_AUDIO_FEATURES)
                list(APPEND _features ${_feature})
            else()
                list(APPEND _features engine-rs/${_feature})
            endif()
        endforeach()
        string(JOIN "," _cargo_features ${_features})
        if(SOUNDFONT_PATH AND "fluidsynth" IN_LIST ARGN)
            set(_soundfont_env "SOUNDFONT_PATH=${SOUNDFONT_PATH}")
        else()
            set(_soundfont_env --unset=SOUNDFONT_PATH)
        endif()
        if(DEFINED ENV{HEXENWAIL_AUDIO_CONFIG})
            set(_cargo_config --offline --config "$ENV{HEXENWAIL_AUDIO_CONFIG}")
        else()
            # Plain CMake uses Cargo's normal registry/cache. Flatpak supplies
            # an offline directory source in the engine build tree.
            unset(_cargo_config)
        endif()
    endif()
    set(_cargo_env ${CMAKE_COMMAND} -E env ${_rust_export_env} CARGO_TARGET_DIR=${_rust_target_dir})
    # Keep the dedicated archives within their stripped release budgets.
    # Leave the client, test archives and standalone Cargo profiles unchanged.
    if(variant STREQUAL "h2ded" OR variant STREQUAL "hwsv")
        list(APPEND _cargo_env CARGO_PROFILE_RELEASE_OPT_LEVEL=s)
    endif()
    set(_cargo_args --release --locked ${_cargo_config} --manifest-path ${_manifest} ${_rust_target_args})
    set(_cargo_build ${CARGO_EXECUTABLE} build ${_cargo_args} --no-default-features --features ${_cargo_features})
    if(RUST_ARCHIVE_ONLY AND RUST_DEPS_ONLY)
        # Nix's manifest-only source has neither generated headers nor the
        # engine build script. Keep only third-party Cargo artifacts.
        set(_packages --package engine-rs)
        if("audio_runtime" IN_LIST ARGN)
            list(APPEND _packages --package engine-audio)
        endif()
        add_custom_target(engine_rs_${variant}
            COMMAND ${_cargo_env} ${_cargo_build}
            COMMAND ${_cargo_env} ${CARGO_EXECUTABLE} clean ${_cargo_args} ${_packages}
            VERBATIM)
        return()
    endif()
    if("debuglog" IN_LIST ARGN)
        # Match the HW_GIT_VERSION selected for the engine, including the
        # no-Git case where quakedef.h supplies HW_BASE_VERSION instead.
        set(_rust_version_env "HW_GIT_VERSION=")
        if(GIT_RESULT EQUAL 0 AND GIT_VERSION)
            set(_rust_version_env "HW_GIT_VERSION=${GIT_VERSION}")
        endif()
        set(_rust_version_header ${UHEXEN2_TOP}/engine/hexen2/quakedef.h)
    endif()
    if("draw_charset" IN_LIST ARGN)
        set(_charset_header ${UHEXEN2_TOP}/engine/h2shared/conchars_yellow.h)
    endif()
    if("platform_web_soft" IN_LIST ARGN)
        set(_sincos_header ${UHEXEN2_TOP}/engine/h2shared/sincos.h)
    endif()
    add_custom_command(
        OUTPUT ${_rust_lib}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/rust/${variant}
        COMMAND ${_cargo_env} ${_soundfont_env} ${_av_env} ${_rust_version_env} ${_cargo_build}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${_rust_out_dir}/${_archive_name} ${_rust_lib}
        DEPENDS ${RUST_ENGINE_RS_DIR}/Cargo.toml
                ${RUST_ENGINE_RS_DIR}/Cargo.lock
                ${_audio_deps}
                ${RUST_ENGINE_RS_DIR}/build.rs
                ${_av_dep}
                ${RUST_ENGINE_RS_SOURCES}
                ${_rust_version_header}
                ${UHEXEN2_TOP}/engine/hexenworld/shared/hufffreq.h
                ${_charset_header}
                ${_sincos_header}
        COMMENT "Building Rust engine archive (${variant}: ${_rust_features})"
        VERBATIM)
    add_custom_target(engine_rs_${variant} DEPENDS ${_rust_lib})
    set(_rust_lib ${_rust_lib} PARENT_SCOPE)
endfunction()
