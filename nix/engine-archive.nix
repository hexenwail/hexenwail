# Configure twice with the same toolchain and dependency probes. CMake owns
# the feature mapping (including optional codecs) and the Cargo invocation;
# the archive's derivation omits the executable sources and packaging steps.
pkgs: variant: attrs:
let
  inherit (pkgs) lib stdenv;
  client = variant == "client";
  flags = (attrs.cmakeFlags or []) ++ [ "-DBUILD_TESTING=OFF" ];
  # Keep shared modules by default, pruning only families gated in lib.rs.
  # A new shared module must not require a second declaration in Nix.
  modules = lib.fileset.fileFilter (file:
    let matches = pattern: builtins.match pattern file.name != null;
    in file.hasExt "rs"
      && (client || !matches "(render_.*|host_render|lightmap_policy|draw_charset|platform_.*|snd_.*)\\.rs")
      && (variant == "hwsv" || !matches "sv_.*_hw\\.rs")
      && (stdenv.hostPlatform.isWindows || !matches "(sys_win|net_win_h2)\\.rs")
      && (!stdenv.hostPlatform.isWindows || file.name != "sys_unix.rs")
  ) ../engine/rust/src;
  rustSrc = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions ([
      ../engine/CMakeLists.txt
      ../engine/rust/Archive.cmake
      ../engine/rust/Cargo.toml
      ../engine/rust/Cargo.lock
      ../engine/rust/build.rs
      modules
      # lib.rs imports these directly from the standalone harness crates.
      ../engine/rust/hashindex/src/ffi.rs
      ../engine/rust/mathlib/src/ffi.rs
      # build.rs always generates the Huffman table.
      ../engine/hexenworld/shared/hufffreq.h
    ] ++ lib.optional (variant != "hwsv") ../engine/hexen2/quakedef.h
      ++ lib.optionals client [
        ../engine/h2shared/conchars_yellow.h
        ../engine/rust/audio/Cargo.toml
        ../engine/rust/audio/Cargo.lock
        ../engine/rust/audio/src
      ] ++ lib.optional (lib.elem "-DUSE_CODEC_FFMPEG=ON" flags) ../engine/rust/audio/ffmpeg.h
        ++ lib.optional (lib.elem "-DWEB_RENDERER=software" flags) ../engine/h2shared/sincos.h);
  };
  configureAttrs = lib.filterAttrs (key: _: lib.elem key [
    "nativeBuildInputs" "buildInputs" "depsBuildBuild" "env" "RUSTFLAGS"
    "HEXENWAIL_AUDIO_CONFIG" "preConfigure" "configurePhase"
  ]) attrs;
  rustArchive = stdenv.mkDerivation (configureAttrs // {
    name = "hexenwail-rust-${variant}";
    src = rustSrc;
    cmakeFlags = flags ++ [ "-DRUST_ARCHIVE_ONLY=${variant}" ];
    buildPhase = ''
      cmake --build . --target engine_rs_${variant}
    '';
    installPhase = ''
      cmake --install . --prefix "$out"
    '';
    # Ship the original Cargo archive to the linker, including for wasm32.
    dontStrip = true;
  });
in
stdenv.mkDerivation (attrs // {
  cmakeFlags = flags ++ [ "-DRUST_ARCHIVE_DIR=${rustArchive}/rust" ];
  passthru = (attrs.passthru or {}) // { inherit rustArchive; };
})
