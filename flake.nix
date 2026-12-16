{
  description = "Hexenwail - modernized Hexen II engine (fork of Hammer of Thyrion / uHexen2)";

  nixConfig = {
    extra-substituters = [ "https://hexenwail.cachix.org" ];
    extra-trusted-public-keys = [ "hexenwail.cachix.org-1:8p4Jk7hUQz7PC4eqiqBl0RtorLGO9QosIaKfRa2EgPE=" ];
  };

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    flake-utils.url = "github:numtide/flake-utils";
    # Official prebuilt Rust toolchains.  Only the WebAssembly builds use it:
    # nixpkgs' rustc ships no wasm32-unknown-emscripten standard library, and
    # the engine's Rust archive is linked into the web client like every
    # other target.  Version pinned by engine/rust/rust-toolchain.toml.
    rust-overlay = {
      url = "github:oxalica/rust-overlay";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs = { self, nixpkgs, flake-utils, rust-overlay }:
    flake-utils.lib.eachSystem [ "x86_64-linux" ] (system:
      let
        pkgs = import nixpkgs {
          inherit system;
          # packages.demodata is marked unfree on purpose (uhexen2-3vmk: the
          # Nov 1997 demo carries Activision's retail EULA and no
          # redistribution grant).  Permit that one derivation by name so a
          # user who wants it gets a working `nix build .#demodata` instead of
          # having to pass --impure; everything else stays refused as before.
          config.allowUnfreePredicate = pkg:
            nixpkgs.lib.getName pkg == "hexen2-demodata";
        };
        pkgsCross64 = import nixpkgs {
          inherit system;
          crossSystem = {
            config = "x86_64-w64-mingw32";
          };
        };

        # Rust for the MinGW cross builds.  The cross rustc carries the
        # x86_64-pc-windows-gnu standard library next to the host one (build
        # scripts still run on Linux), and it is in cache.nixos.org, so this
        # costs a download, not a compiler build.  depsBuildBuild puts the
        # native cc on PATH for rustc to link those build scripts with.
        rustCrossWin64 = {
          nativeBuildInputs = [
            pkgsCross64.buildPackages.cargo
            pkgsCross64.buildPackages.rustc
          ];
          depsBuildBuild = [ pkgs.stdenv.cc ];
        };

        # Rust for the WebAssembly client: the official toolchain named by
        # engine/rust/rust-toolchain.toml, with its wasm32-unknown-emscripten
        # target.  engine/CMakeLists.txt passes that triple to cargo whenever
        # it is configured through emcmake.
        rustWasm = (rust-overlay.lib.mkRustBin { } pkgs).fromRustupToolchainFile
          ./engine/rust/rust-toolchain.toml;

        # Version: extracted from engine/hexen2/quakedef.h HW_BASE_VERSION
        version = let
          lines = builtins.split "\n" (builtins.readFile ./engine/hexen2/quakedef.h);
          matches = builtins.filter (x: builtins.isString x &&
            builtins.match ".*HW_BASE_VERSION.*" x != null) lines;
          line = builtins.head matches;
          parts = builtins.split "\"" line;
          strs = builtins.filter builtins.isString parts;
        in builtins.elemAt strs 1;

        # Source filter: what the CMake builds actually read, and nothing else.
        #
        # An allowlist rather than a denylist, because the failure modes are
        # not symmetric: forgetting to deny something silently costs cache
        # hits forever, while forgetting to allow something fails the build
        # immediately and loudly.  Note this runs *after* git has already
        # dropped .gitignored paths (result, capture.rdc, the demo tarball,
        # build artefacts), so it only has to reason about tracked files.
        #
        # Why each entry is here -- check before removing one:
        #   CMakeLists.txt  the root list; `utils` configures against it
        #                   (BUILD_UTILS=ON), the engine packages `cd engine`
        #   engine          the client, h2ded and the WASM build
        #   utils           qbsp/light/vis/hcc et al
        #   hw_utils        the HexenWorld master server and rcon clients
        #   common          shared sources, pulled in by all three lists above
        #   scripts         utils/CMakeLists.txt reads it (mk_header.c)
        #   libs            vendored libTiMidity, compiled into the engine as
        #                   the tier-2 MIDI fallback codec when
        #                   USE_CODEC_TIMIDITY is on (always, for WASM and for
        #                   any build without FluidSynth) -- uhexen2-unvi
        #   oslibs          NOT optional despite no literal path in any
        #                   CMakeLists: engine/CMakeLists.txt reaches it as
        #                   ${UHEXEN2_TOP}/oslibs for the codecs, and for the
        #                   prebuilt Windows SDL3 a non-nix Windows build
        #                   takes (.#win64 links sdl3PatchedWin64 instead)
        #
        # Deliberately absent, and the reason it is safe: flake.nix,
        # flake.lock and shell-wasm.nix (a source copy of the recipe is not a
        # build input -- keeping them meant every flake edit rebuilt every
        # package from scratch), assets, patches, tools, LICENSE and
        # the legacy top-level Makefile (not read by any CMake build).  The
        # release package reaches scripts/, oslibs/ and COPYING through
        # ${self}, which is the unfiltered flake source, so trimming here
        # cannot starve it.
        filteredSrc =
          let
            root = toString ./.;
            keep = [
              "CMakeLists.txt"
              "engine"
              "utils"
              "hw_utils"
              "common"
              "scripts"
              "oslibs"
              "libs"
            ];
          in pkgs.lib.cleanSourceWith {
            src = ./.;
            filter = path: type:
              let
                rel = pkgs.lib.removePrefix (root + "/") (toString path);
                top = builtins.head (pkgs.lib.splitString "/" rel);
              in
                builtins.elem top keep
                # Docs travelling inside a kept tree are still just docs.
                && !(type == "regular" && pkgs.lib.hasSuffix ".md" rel);
          };

        # The HexenC sources, and only those: input to `packages.gamecode`.
        #
        # A second filter rather than a "gamecode" entry in filteredSrc's
        # allowlist, and the asymmetry is the whole point.  hcc reads .hc
        # files; no CMake build does.  Sharing one source would make every
        # gamecode edit rebuild the engine, h2ded, both mingw cross builds,
        # the WASM build and the toolchain, and invalidate their cache
        # entries for every user -- while a .hc file cannot affect a single
        # byte of any of them.  Keeping the filters separate leaves the
        # engine's input hash untouched by anything under gamecode/.
        #
        # Scoped to gamecode/hc, not gamecode/: the siblings are res/, devel/,
        # mapfixes/ and hc-unused/, none of which hcc reads.
        gamecodeSrc =
          let
            root = toString ./.;
          in pkgs.lib.cleanSourceWith {
            name = "hexenwail-gamecode-src";
            src = ./.;
            filter = path: type:
              let
                rel = pkgs.lib.removePrefix (root + "/") (toString path);
              in
                rel == "gamecode" || rel == "gamecode/hc"
                || pkgs.lib.hasPrefix "gamecode/hc/" rel
                # The field-set gate and its golden tables (uhexen2-uhub).
                # Widening this filter means a checker edit rebuilds the
                # gamecode, which is correct -- the check is part of what
                # producing a progs.dat means -- and still leaves the engine's
                # filteredSrc hash untouched, which is the point of keeping the
                # two filters apart.
                || rel == "gamecode/fieldsets"
                || pkgs.lib.hasPrefix "gamecode/fieldsets/" rel
                # The two HexenWorld string tables the client needs (#214),
                # named file by file: the rest of res/ is server configs
                # nothing here installs.
                || rel == "gamecode/res" || rel == "gamecode/res/hw"
                || rel == "gamecode/res/siege"
                || rel == "gamecode/res/hw/strings.txt"
                || rel == "gamecode/res/siege/strings.txt"
                # The changelog, because the ident-stamp gate below checks the
                # marker date against its newest fork entry.  A prose edit to
                # it now rebuilds the gamecode, which is the price of having
                # the changelog be load-bearing; the engine's filteredSrc is
                # still untouched, which is the property that matters.
                || rel == "gamecode/README"
                || rel == "tools"
                || rel == "tools/qcdis.py"
                || rel == "tools/check_progs_fields.py"
                # The HexenWorld freeze gate (#767); its baselines are in
                # gamecode/fieldsets/ with the field tables.
                || rel == "tools/hw_freeze.py";
          };

        # Dr. MinGW's runtime -- the post-mortem handler we ship beside the
        # Windows binaries.  It is here rather than in nixpkgs because nixpkgs
        # does not package it, and it is worth the vendoring: we cross-compile
        # with mingw and so emit DWARF, which means the entire native Windows
        # crash-debugging stack (WinDbg, procdump, Windows Error Reporting
        # minidumps) cannot symbolize our binaries -- they all expect PDB.
        # Dr. MinGW reads DWARF, and its exchndl.dll writes a backtrace with
        # no debugger attached and nothing for the player to install.
        #
        # symsrv.dll and symsrv.yes are deliberately dropped: they exist to
        # pull symbols from Microsoft's server, which would have the handler
        # make a network request at crash time.  uhexen2-hger.
        drmingw = pkgs.stdenvNoCC.mkDerivation rec {
          pname = "drmingw-runtime";
          version = "0.9.13";

          src = pkgs.fetchurl {
            url = "https://github.com/jrfonseca/drmingw/releases/download/${version}/drmingw-${version}-win64.7z";
            hash = "sha256-okBKKuPgM4a1eb3ZjS048fauy/cWfZB+6v9E81CXoOA=";
          };

          nativeBuildInputs = [ pkgs.p7zip ];
          unpackPhase = "7z x $src";

          installPhase = ''
            mkdir -p $out/bin $out/licenses
            for dll in exchndl.dll mgwhelp.dll dbghelp.dll dbgcore.dll; do
              install -Dm755 drmingw-${version}-win64/bin/$dll $out/bin/$dll
            done
            install -Dm644 drmingw-${version}-win64/doc/LICENSE.txt \
              $out/licenses/LICENSE.drmingw
            install -Dm644 drmingw-${version}-win64/doc/LICENSE-libdwarf.txt \
              $out/licenses/LICENSE.libdwarf
            install -Dm644 drmingw-${version}-win64/doc/LICENSE-zlib.txt \
              $out/licenses/LICENSE.zlib
          '';

          meta.description = "Dr. MinGW post-mortem exception handler (runtime DLLs)";
        };

        # SDL3 with its Vulkan GPU backend reusing descriptor sets that were
        # already written with the same resources.  Stock SDL allocates and
        # rewrites a set on every texture change, ~7200 descriptor writes a
        # frame on courtyard under -gpu; with the patch 99.8% of fetches hit
        # and a frame gets ~0.13 ms cheaper on the Tesla P4 (417 -> 443 fps,
        # paired A/B medians, 2026-11-30).  Linux and the nix Windows build
        # (sdl3PatchedWin64 below); macOS uses Homebrew's SDL, so it gets it
        # only from an SDL release.  Drop once upstream SDL has it (the patch
        # header says what it does).
        #
        # sdl3-vk-track-resource.patch replaces the linear scan SDL does
        # over a command buffer's used textures/samplers/buffers on every
        # binding change with a hash set.  Independent of the first patch;
        # either can be dropped on its own.  Same box and view, paired
        # rounds: stock 414 fps, descriptor cache 437, both patches 453
        # (+8.3%, 0.2 ms a frame); GL 488.
        #
        # sdl3-vk-defrag-while-recording.patch is a fix, not a speedup:
        # with no window claimed (-gpuheadless) SDL_CreateGPUTexture's own
        # barrier submit ran the memory defragmenter while the engine's
        # frame command buffer was still recording, moving textures that
        # buffer had already sampled (VUID-vkCmdDraw-None-09600 on courtyard
        # at -fsaa 4 with bloom; tools/gpu-validation-check.sh).  Keep it
        # until upstream SDL defers the defragmenter the same way.
        #
        # sdl3-vk-3d-layercount.patch: SDL's whole-texture barrier gave a
        # 3D (2D_ARRAY_COMPATIBLE) image layerCount 1, which under
        # VK_KHR_maintenance9 means slice 0 only; it now passes
        # VK_REMAINING_ARRAY_LAYERS as SDL's subresource barrier already
        # does.  Clears WARNING-VkImageSubresourceRange-layerCount-compatibility
        # on the LUTs and the light grid.  Drop once upstream has it.
        sdl3Patched = pkgs.sdl3.overrideAttrs (old: {
          patches = (old.patches or []) ++ [
            ./patches/sdl3-vk-descriptor-cache.patch
            ./patches/sdl3-vk-track-resource.patch
            ./patches/sdl3-vk-defrag-while-recording.patch
            ./patches/sdl3-vk-3d-layercount.patch
          ];
        });

        # The same SDL3, cross-built for .#win64, whose -gpu also starts on
        # Vulkan.  It replaces the vendored oslibs/windows/SDL3 (stock 3.4.12)
        # in the nix Windows build only: it imports the same system DLLs
        # (msvcrt and Win32, no MinGW runtime) and carries the same Vulkan and
        # D3D12 GPU drivers.  A CMake build on Windows without these flags
        # still takes the vendored copy.
        #
        # OpenGL has to be switched back on by hand.  nixpkgs gates it on
        # `availableOn hostPlatform libGL`, and Mesa does not build for
        # MinGW, so the cross SDL3 comes out with SDL_OPENGL=OFF -- no WGL
        # at all, although WGL needs nothing but opengl32.dll, which every
        # Windows has.  That shipped from #623 until this fix: the default
        # GL renderer died at startup with "Couldn't set video mode: SDL not
        # configured with OpenGL/WGL support", and only -gpu worked.  The
        # vendored DLL has always had it.  GLES stays off: on Windows it
        # needs ANGLE's EGL, which we do not ship, and no Windows build
        # takes the GLES path.  postInstall fails the build if WGL goes
        # missing again, so this cannot ship silently twice.
        sdl3PatchedWin64 = pkgsCross64.sdl3.overrideAttrs (old: {
          patches = (old.patches or []) ++ [
            ./patches/sdl3-vk-descriptor-cache.patch
            ./patches/sdl3-vk-track-resource.patch
            ./patches/sdl3-vk-defrag-while-recording.patch
            ./patches/sdl3-vk-3d-layercount.patch
          ];
          # A later -D wins in CMake, so this overrides nixpkgs' OFF.
          cmakeFlags = (old.cmakeFlags or []) ++ [ "-DSDL_OPENGL=ON" ];
          postInstall = (old.postInstall or "") + ''
            dll=$out/bin/SDL3.dll
            [ -f "$dll" ] || { echo "sdl3PatchedWin64: no $dll" >&2; exit 1; }
            for sym in wglCreateContext wglGetProcAddress; do
              grep -qa "$sym" "$dll" || {
                echo "sdl3PatchedWin64: $sym missing from SDL3.dll -- built without WGL, the GL renderer cannot start" >&2
                exit 1
              }
            done
            if grep -qa "SDL not configured with OpenGL/WGL support" "$dll"; then
              echo "sdl3PatchedWin64: SDL3.dll carries the no-WGL stub" >&2
              exit 1
            fi
          '';
        });

        # The engine uses fluidsynth only as an offline synth
        # (fluid_synth_write_s into its own mixer, midi_fluid.c), so none
        # of its audio drivers are needed -- and nixpkgs' hard-links
        # PulseAudio, JACK and libgomp.
        #
        # Nor libsndfile (GitHub #168).  fluidsynth needs it only to
        # decode SF3 samples, and does so through sf_open_virtual with an
        # autodetected format, so a crafted soundfont reaches every
        # libsndfile parser -- 1.2.2, five CVEs open against the pinned
        # nixpkgs rev (two of them backported upstream since — see
        # docs/security/libsndfile-audit-2026-11.md), no release since
        # 2023.  patches/fluidsynth-sf3-vorbisfile.patch decodes SF3
        # samples with libvorbisfile instead (already shipped for music),
        # opening Ogg Vorbis and nothing else, with libsndfile's peak
        # normalisation reproduced sample for sample.  SF3 keeps working;
        # libsndfile and its FLAC/mpg123/LAME codecs leave the bundle.
        # Every Linux build links this one: linux-fhs bundles it, and the
        # NixOS package (linuxBuildAttrs) builds against it, so no Linux
        # build parses a soundfont with libsndfile.  disallowedRequisites
        # below holds that.  (The NixOS closure still carries libsndfile,
        # through SDL3 -> libpulseaudio -> libpulsecommon, which links it
        # for PulseAudio's sample-file API.  SDL never calls that, so no
        # game file reaches it; it is not the parse path #168 is about.)
        fluidsynthPortable = pkgs.fluidsynth.overrideAttrs (old: {
          patches = (old.patches or []) ++ [ ./patches/fluidsynth-sf3-vorbisfile.patch ];
          buildInputs = (pkgs.lib.filter (p: (p.pname or "") != "libsndfile") old.buildInputs)
            ++ [ pkgs.libvorbis pkgs.libogg ];
          cmakeFlags = (old.cmakeFlags or []) ++ [
            "-Denable-pulseaudio=off" "-Denable-jack=off" "-Denable-pipewire=off"
            "-Denable-openmp=off" "-Denable-dbus=off" "-Denable-systemd=off"
            "-Denable-sdl2=off" "-Denable-sdl3=off" "-Denable-portaudio=off"
            "-Denable-readline=off" "-Denable-ladspa=off" "-Denable-oss=off"
            "-Denable-libsndfile=off"
          ];
          env = (old.env or {}) // {
            NIX_CFLAGS_COMPILE = "-DHEXENWAIL_VORBISFILE";
            NIX_LDFLAGS = "-lvorbisfile -lvorbis -logg";
          };
          disallowedRequisites = map (o: pkgs.libsndfile.${o}) pkgs.libsndfile.outputs;
        });

        # The launcher environment that makes `nix run` load the Mesa from
        # this flake's pin instead of the host's driver.  Why, and what is
        # kept from the host: scripts/nix-gl-env.sh.  packages.nixos-bundled
        # sources it; checks.portable-gl tests the very same file.
        glEnv = pkgs.runCommand "hexenwail-gl-env" { } ''
          substitute ${./scripts/nix-gl-env.sh} $out \
            --subst-var-by mesa ${pkgs.mesa} \
            --subst-var-by mesaVersion ${pkgs.mesa.version}
        '';

      in
      {
        packages = let
          # Shared build configuration for Linux builds
          linuxBuildAttrs = {
            pname = "hexenwail";
            inherit version;

            src = filteredSrc;

            nativeBuildInputs = with pkgs; [
              cmake
              pkg-config
              # engine/rust is linked into every engine target; there is no
              # C fallback to build without it.
              cargo
              rustc
            ];

            buildInputs = with pkgs; [
              sdl3Patched
              libGL
              libvorbis      # Vorbis support
              libogg
              alsa-lib       # ALSA audio support
              fluidsynthPortable # MIDI synthesis, SF3 through libvorbisfile (#168)
              libxmp         # XMP tracker music codec
              opusfile       # Opus codec support
              soundfont-fluid # GM soundfont for FluidSynth
            ];

            # CMake is in engine subdirectory
            preConfigure = ''
              cd engine
            '';

            cmakeFlags = [
              "-DUSE_CODEC_VORBIS=ON"
              "-DUSE_ALSA=ON"
              "-DSOUNDFONT_PATH=${pkgs.soundfont-fluid}/share/soundfonts/FluidR3_GM2-2.sf2"
            ];

            meta = with pkgs.lib; {
              description = "Hexenwail - modernized Hexen II engine (OpenGL 4.3)";
              longDescription = ''
                Hexenwail is a modern GL 4.3 fork of Hammer of Thyrion / uHexen2,
                the definitive Hexen II engine. SDL3, GLSL shaders, gamepad support,
                and a clean codebase for Linux and Windows.

                Note: This package only provides the game engine. You need the original
                game data files (pak0.pak, pak1.pak) from the commercial game to play.
              '';
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.linux;
              maintainers = [ ];
              mainProgram = "hexenwail";
            };
          };
        in {
          # OpenGL version (hexenwail) - NixOS build with Nix store rpaths
          # NOTE: Uses CMake build system
          nixos = pkgs.stdenv.mkDerivation (linuxBuildAttrs // {
            # USE_SDL_GPU (on by default) compiles the SDL_GPU backend's
            # SPIR-V at build time and links it in (#340 decision 6).  Here
            # and in .#win64 only, not in linuxBuildAttrs: gles cannot build
            # the backend, and h2ded/hwsv configure with USE_SDL_GPU=OFF.
            nativeBuildInputs = linuxBuildAttrs.nativeBuildInputs ++ [ pkgs.glslang ];

            # `nix flake check` (and every `nix build .#nixos`) runs this:
            # the engine must install an executable hexenwail.  Kept on the
            # `nixos` override only, not in linuxBuildAttrs -- h2ded
            # and hwsv share those attrs with different binaries, so a
            # shared check asserting hexenwail would fail them.  GitHub #481.
            doInstallCheck = true;
            installCheckPhase = ''
              runHook preInstallCheck
              test -x $out/bin/hexenwail
              runHook postInstallCheck
            '';

            installPhase = ''
              runHook preInstall

              mkdir -p $out/bin

              # No $out/share/hexenwail here, deliberately.  This output
              # carries no gamecode -- referencing packages.gamecode from the
              # engine derivation would put it in this .drv's hash and make
              # every .hc edit rebuild the engine (uhexen2-r32l).  An EMPTY
              # share/hexenwail is worse than none: PR_FindBundleDir's layer 2
              # matches on the directory existing, so it would shadow layer 3's
              # BUNDLED_GAMECODE_DIR for any packager who set one.
              # packages.nixos-bundled composes this output with the gamecode
              # afterwards; that is what packages.default and apps.default
              # point at.  uhexen2-9die.

              # Install the OpenGL binary from CMake build directory
              install -Dm755 bin/hexenwail $out/bin/hexenwail


              runHook postInstall
            '';
          });

          # The engine plus the gamecode it should run: what `nix run` and
          # `nix profile install` give you.  uhexen2-9die.
          #
          # Composed here rather than inside `nixos` because of uhexen2-r32l's
          # constraint -- an engine derivation that referenced ${gamecode}
          # would carry it in its .drv hash, and every .hc edit would rebuild
          # the engine, h2ded, both mingw cross builds and the WASM build.
          # Same trick `linux-fhs` already uses on this output.
          #
          # The binary is COPIED, not symlinked.  PR_FindBundleDir() resolves
          # the bundle relative to Sys_GetExeDir(), which reads
          # /proc/self/exe, and that resolves through a symlink to the real
          # target -- so a symlinkJoin would send the lookup back to the
          # gamecode-less `nixos` output and find nothing.
          #
          # Layout matches the release tree's: bin/hexenwail with the gamecode
          # at ../share/hexenwail, which is PR_FindBundleDir()'s layer 2.
          # hw/ and siege/ progs are withheld here for the same reason as in
          # the release derivation -- see the note there.  Their strings.txt
          # tables ship: client text data, not bytecode (#214).
          nixos-bundled =
            let
              nixosPkg = self.packages.${system}.nixos;
              gamecodePkg = self.packages.${system}.gamecode;
              jshexen2Pkg = self.packages.${system}.gamecode-jshexen2;
            in pkgs.runCommand "hexenwail-bundled-${nixosPkg.version}" {
              meta = nixosPkg.meta // {
                description = "${nixosPkg.meta.description} (with bundled gamecode)";
              };
              passthru = { inherit (nixosPkg) version; };
            } ''
              # bin/hexenwail is the launcher that points the GL and Vulkan
              # loaders at our own Mesa (glEnv, scripts/nix-gl-env.sh) and
              # execs the engine, libexec/hexenwail/bin/hexenwail.  Still
              # named hexenwail, so `pkill -x hexenwail` and the process list
              # read as before.  PR_FindBundleDir looks in
              # <exedir>/../share/hexenwail, which from there is
              # libexec/hexenwail/share: a symlink to the real share/ below.
              mkdir -p $out/bin $out/libexec/hexenwail/bin
              cp ${nixosPkg}/bin/hexenwail $out/libexec/hexenwail/bin/hexenwail
              chmod +w $out/libexec/hexenwail/bin/hexenwail
              ln -s ../../share $out/libexec/hexenwail/share
              install -Dm644 ${glEnv} $out/libexec/hexenwail/gl-env.sh
              cat > $out/bin/hexenwail <<EOF
              #!${pkgs.runtimeShell}
              . $out/libexec/hexenwail/gl-env.sh
              exec -a "\$0" $out/libexec/hexenwail/bin/hexenwail "\$@"
              EOF
              chmod 755 $out/bin/hexenwail

              install -Dm644 \
                ${gamecodePkg}/share/hexenwail/data1/progs.dat \
                ${gamecodePkg}/share/hexenwail/data1/progs2.dat \
                -t $out/share/hexenwail/data1
              install -Dm644 \
                ${gamecodePkg}/share/hexenwail/portals/progs.dat \
                -t $out/share/hexenwail/portals
              # HexenWorld string tables for the client (#214): text data,
              # not bytecode, so the hw/siege progs withholding elsewhere
              # does not apply to them.
              install -Dm644 ${gamecodePkg}/share/hexenwail/hw/strings.txt \
                -t $out/share/hexenwail/hw
              install -Dm644 ${gamecodePkg}/share/hexenwail/siege/strings.txt \
                -t $out/share/hexenwail/siege
              # sv_gamecode 3, jsHexen2-progs (GitHub #731): a sibling
              # namespace, so value 1's flat paths above are unchanged.
              cp -r ${jshexen2Pkg}/share/hexenwail/variants $out/share/hexenwail/
            '';

          # Same composition for the dedicated server.  h2ded runs
          # PR_LoadProgs() exactly as the client does, so a bare .#h2ded has
          # the same gap -- and it is the engine used for headless gamecode
          # investigation, where running Raven's progs instead of ours would
          # quietly invalidate the run.  uhexen2-9die.
          h2ded-bundled =
            let
              h2dedPkg = self.packages.${system}.h2ded;
              gamecodePkg = self.packages.${system}.gamecode;
              jshexen2Pkg = self.packages.${system}.gamecode-jshexen2;
            in pkgs.runCommand "hexenwail-h2ded-bundled-${h2dedPkg.version}" {
              meta = h2dedPkg.meta // {
                description = "${h2dedPkg.meta.description} (with bundled gamecode)";
              };
              passthru = { inherit (h2dedPkg) version; };
            } ''
              mkdir -p $out/bin
              cp ${h2dedPkg}/bin/h2ded $out/bin/h2ded
              chmod +w $out/bin/h2ded

              install -Dm644 \
                ${gamecodePkg}/share/hexenwail/data1/progs.dat \
                ${gamecodePkg}/share/hexenwail/data1/progs2.dat \
                -t $out/share/hexenwail/data1
              install -Dm644 \
                ${gamecodePkg}/share/hexenwail/portals/progs.dat \
                -t $out/share/hexenwail/portals
              cp -r ${jshexen2Pkg}/share/hexenwail/variants $out/share/hexenwail/
            '';

          # HexenWorld dedicated server with bundled gamecode.  hwsv needs
          # hw/hwprogs.dat to start -- see FS_Init's GAME_HEXENWORLD gate.
          # A bare .#hwsv has the same gap as .#h2ded vs Raven's progs.dat,
          # and hwprogs.dat has no retail equivalent a user could supply
          # instead -- it only ever came from Raven's free release, compiled
          # from source in this tree.  uhexen2-9die.  hwsv finds the copy
          # under $out/share/hexenwail by itself when the gamedir has none
          # (PR_LoadBundledHWProgs, #37); one in the gamedir still wins.
          hwsv-bundled =
            let
              hwsvPkg = self.packages.${system}.hwsv;
              gamecodePkg = self.packages.${system}.gamecode;
            in pkgs.runCommand "hexenwail-hwsv-bundled-${hwsvPkg.version}" {
              meta = hwsvPkg.meta // {
                description = "${hwsvPkg.meta.description} (with bundled gamecode)";
              };
              passthru = { inherit (hwsvPkg) version; };
            } ''
              mkdir -p $out/bin
              cp ${hwsvPkg}/bin/hwsv $out/bin/hwsv
              chmod +w $out/bin/hwsv

              install -Dm644 \
                ${gamecodePkg}/share/hexenwail/hw/hwprogs.dat \
                -t $out/share/hexenwail/hw
              # The server indexes strings.txt too (PF_print_indexed), and
              # without HW's table it finds data1's or portals' and stops the
              # gamecode on the first obituary past their end (#214).
              install -Dm644 ${gamecodePkg}/share/hexenwail/hw/strings.txt \
                -t $out/share/hexenwail/hw
              install -Dm644 ${gamecodePkg}/share/hexenwail/siege/strings.txt \
                -t $out/share/hexenwail/siege
            '';

          default = self.packages.${system}.nixos-bundled;

          # The desktop client on the GL ES 3.0 tier (-DUSE_GLES=ON): the
          # render path the WebGL2 build takes, compiled natively so CI can
          # gate it on every push.  Without an output it could only be built
          # by hand, so ES-tier breakage surfaced in the browser first
          # (GitHub #150 d).  Engine only, like .#nixos.
          gles = pkgs.stdenv.mkDerivation (linuxBuildAttrs // {
            pname = "hexenwail-gles";
            cmakeFlags = linuxBuildAttrs.cmakeFlags ++ [ "-DUSE_GLES=ON" ];
            installPhase = ''
              runHook preInstall
              install -Dm755 bin/hexenwail $out/bin/hexenwail
              runHook postInstall
            '';
          });

          # Dedicated server (h2ded) — headless, links only libm/libc.
          # A separate output rather than a flag on `nixos` so CI can build it
          # on every push: nothing else compiles the SERVERONLY half of the
          # shared sources, so without a gate it silently rots.
          h2ded = pkgs.stdenv.mkDerivation (linuxBuildAttrs // {
            pname = "hexenwail-h2ded";

            # The client's buildInputs are still needed even though h2ded links
            # none of them: engine/CMakeLists.txt looks up SDL3, OpenGL and ALSA
            # as REQUIRED for any Unix configure, not just the client target.
            # USE_SDL_GPU=OFF: the client target, which this build never
            # builds, would otherwise make configure require glslang (#340
            # decision 6).  The server sources never see the define.
            cmakeFlags = linuxBuildAttrs.cmakeFlags ++ [ "-DBUILD_DEDICATED=ON" "-DUSE_SDL_GPU=OFF" ];

            # Build only the server; the default target would also rebuild the
            # whole client, which .#nixos already covers.
            buildFlags = [ "h2ded" ];

            installPhase = ''
              runHook preInstall

              install -Dm755 bin/h2ded $out/bin/h2ded

              runHook postInstall
            '';

            meta = linuxBuildAttrs.meta // {
              description = "Hexenwail dedicated server (headless h2ded)";
              longDescription = ''
                Headless Hexen II server built from the shared engine sources
                with -DSERVERONLY: no renderer, video, sound or input.

                Note: you still need the original game data files (pak0.pak,
                pak1.pak) from the commercial game to host a server.
              '';
              mainProgram = "h2ded";
            };
          });

          # HexenWorld dedicated server (hwsv) — Raven's QuakeWorld-derived
          # multiplayer fork.  A separate engine that shares h2shared, not a
          # mode of h2ded, so h2ded's coverage buys it nothing: this is the
          # only build anywhere that compiles engine/hexenworld/{server,shared}
          # or the -DH2W flavour of the shared sources.  Ungated it rots, which
          # is what it had been doing.  GitHub #35.
          hwsv = pkgs.stdenv.mkDerivation (linuxBuildAttrs // {
            pname = "hexenwail-hwsv";

            # BUILD_HEXENWORLD is not h2ded's story with a different name.  It
            # gates whether add_executable(hwsv) is reached at all, so the flag
            # has to be set at *configure* time; buildFlags alone would ask for
            # a target that the generated build system does not contain.  Both
            # are needed -- the flag to create the target, buildFlags to build
            # that one and not the client.
            # USE_SDL_GPU=OFF: see .#h2ded.
            cmakeFlags = linuxBuildAttrs.cmakeFlags ++ [ "-DBUILD_HEXENWORLD=ON" "-DUSE_SDL_GPU=OFF" ];
            buildFlags = [ "hwsv" ];

            installPhase = ''
              runHook preInstall

              install -Dm755 bin/hwsv $out/bin/hwsv

              runHook postInstall
            '';

            meta = linuxBuildAttrs.meta // {
              description = "Hexenwail HexenWorld dedicated server (headless hwsv)";
              longDescription = ''
                Headless HexenWorld server, built with -DH2W -DSERVERONLY from
                engine/hexenworld plus the shared engine sources: its own
                protocol, its own gamecode and its own client prediction, with
                no renderer, video, sound or input.

                Note: you still need the original game data files (pak0.pak,
                pak1.pak) from the commercial game, and additionally the
                official HexenWorld data (hw/pak4.pak) -- the engine refuses to
                start without it.
              '';
              mainProgram = "hwsv";
            };
          });

          # Map/model toolchain (utils/) and HexenWorld servers (hw_utils/).
          # Configures the repo root rather than engine/, with the engine
          # switched off: the tools are plain C with no external dependencies
          # at all, so this needs neither buildInputs nor pkg-config, and
          # skipping the engine keeps SDL3/OpenGL/ALSA out of the closure.
          # install(TARGETS) in the two CMakeLists means the stock installPhase
          # already places all 19 binaries in $out/bin; postInstall adds a 20th.
          utils = pkgs.stdenv.mkDerivation {
            pname = "hexenwail-utils";
            inherit version;

            src = filteredSrc;

            nativeBuildInputs = [ pkgs.cmake ];

            cmakeFlags = [
              "-DBUILD_ENGINE=OFF"
              "-DBUILD_UTILS=ON"
            ];

            # jshexen2-hcc is the recommended HexenC compiler: it builds the
            # gamecode we ship (#796), so a mod built with it gets the same
            # code generation.  Our hcc and dhcc still ship, frozen except
            # for crash fixes, for what upstream lacks: version 7 progs,
            # dhcc, -os, -dumpaliases, field-typed locals, #1 builtins.
            postInstall = ''
              install -Dm755 ${self.packages.${system}.jshexen2-hcc}/bin/jshexen2-hcc \
                -t $out/bin
            '';

            meta = with pkgs.lib; {
              description = "Hexen II map, model and server tools (qbsp, light, vis, jshexen2-hcc, hcc, ...)";
              longDescription = ''
                The Hexen II mapping and modding toolchain: qbsp, light, vis and
                jsh2colour for compiling maps, jshexen2-hcc (recommended; it
                builds the bundled gamecode) and hcc/dhcc for HexenC bytecode,
                genmodel for .mdl files, pak/qfiles for archives, plus the
                HexenWorld master server and rcon clients.
              '';
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.linux;
              maintainers = [ ];
            };
          };

          # SDL_shadercross: SDL's SPIR-V -> DXIL/MSL/JSON cross-compiler,
          # used by the `shaders_cross` CMake target (engine/cmake/
          # CrossCompileShaders.cmake) for the SDL_GPU D3D12 and Metal
          # drivers.  GitHub #448.
          #
          # Not in nixpkgs, so it is built here from the upstream repo.
          # Upstream has no tags or releases, so the pin is a commit on
          # master (2026-09-03); the hash is the tarball hash, verified
          # with nix-prefetch-url and an independent sha256sum.
          #
          # Non-vendored build: the repo's external/ submodules (SPIRV-Cross,
          # SPIRV-Headers, SPIRV-Tools, DirectXShaderCompiler) are only for
          # SDLSHADERCROSS_VENDORED=ON, which would build DXC/LLVM from
          # source -- infeasible for CI.  With VENDORED=OFF the fetch has no
          # submodules and the empty external/ dirs are never touched; the
          # build finds spirv-cross (shared, with its installed CMake config)
          # and DirectXShaderCompiler (headers in the dev output) through
          # CMAKE_PREFIX_PATH.  Upstream's CMakeLists shadows a -D
          # DirectXShaderCompiler_ROOT with its own nonexistent path, so
          # there is nothing to override there.
          sdl3-shadercross = pkgs.stdenv.mkDerivation {
            pname = "sdl3-shadercross";
            version = "3.0.0";

            src = pkgs.fetchurl {
              url = "https://github.com/libsdl-org/SDL_shadercross/archive/1ff05bec573988a98ef9e0260b4da44f512b8367.tar.gz";
              hash = "sha256-YKrjX/cb0dX4WzY+nQd6hrsn3TYzPEJoXlbC/VQRdNI=";
            };

            nativeBuildInputs = [ pkgs.cmake ];

            buildInputs = with pkgs; [
              sdl3
              spirv-cross
              # Both outputs: libdxcompiler/libdxil are in out, dxcapi.h in dev.
              directx-shader-compiler
              directx-shader-compiler.dev
            ];

            cmakeFlags = [
              # See the note above: vendored would build DXC/LLVM from source.
              "-DSDLSHADERCROSS_VENDORED=OFF"
              # As a top-level project upstream defaults this ON; the flake
              # never packages anything.
              "-DSDLSHADERCROSS_INSTALL_CPACK=OFF"
            ];

            meta = with pkgs.lib; {
              description = "SDL library for cross-compiling SPIR-V shaders to DXIL, MSL and JSON (SDL3_shadercross)";
              homepage = "https://github.com/libsdl-org/SDL_shadercross";
              license = licenses.zlib;
              platforms = platforms.linux;
              mainProgram = "shadercross";
              maintainers = [ ];
            };
          };

          # hcc as it was when hw and siege were audited against Raven's
          # HexenWorld 0.15 bytecode (#706, f3789138e), kept for those two
          # trees alone (#767).  HexenWorld game code is frozen so existing
          # servers keep their behaviour, and the compiler is part of that:
          # hcc changes after the audit compile Raven's own 0.15 source
          # differently from Raven's binary.  #732's two-call fix changes
          # 11 hw and 9 siege functions (ai_pain, mezzo_run_think, ...),
          # #739 widens what a recursive call saves, and #741 pools
          # temporaries.  This one compiles hw-0.15 and siege-0.15 to code
          # tools/hw_freeze.py cannot tell from Raven's (0 records differ).
          #
          # Fetched by hash from this repository at that commit, only the
          # three directories hcc reads, and compiled the way
          # utils/CMakeLists.txt compiles hcc.  Installed as hcc-hw so it
          # cannot shadow the current hcc in a build that has both.
          hcc-hw = pkgs.stdenv.mkDerivation {
            pname = "hexenwail-hcc-hw";
            version = "f3789138e";

            src = pkgs.fetchFromGitHub {
              owner = "hexenwail";
              repo = "hexenwail";
              rev = "f3789138ead835dc02705a3e319071c256098ccb";
              sparseCheckout = [ "utils/hcc" "utils/common" "common" ];
              hash = "sha256-L/8rMPA6b2HiJJyKgxHJC6tOSY4AcMY3JGS5RUQ+Rso=";
            };

            dontConfigure = true;
            buildPhase = ''
              runHook preBuild
              $CC -O2 -Wall -DNDEBUG=1 -Iutils/hcc -Iutils/common -Icommon \
                -o hcc-hw utils/hcc/*.c \
                utils/common/byteordr.c utils/common/cmdlib.c \
                utils/common/util_io.c common/crc.c common/q_endian.c \
                common/qsnprint.c common/strlcat.c common/strlcpy.c -lm
              runHook postBuild
            '';
            installPhase = ''
              runHook preInstall
              install -Dm755 hcc-hw $out/bin/hcc-hw
              runHook postInstall
            '';

            meta = with pkgs.lib; {
              description = "hcc as of the HexenWorld 0.15 audit, which compiles gamecode/hc/hw and gamecode/hc/siege";
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.linux;
              mainProgram = "hcc-hw";
            };
          };

          # The HexenC gamecode, compiled to progs bytecode: h2 and portals
          # with upstream jsHexen2-hcc (#796), hw and siege with hcc-hw.
          #
          # This exists because gamecode fixes were rotting in place: nothing
          # in the build touched gamecode/, so a .hc edit that did not even
          # parse would land green, and every fix we made was inert for
          # players -- who run Raven's retail 1997 progs.dat.  Wiring it into
          # CI makes the compiler the gate.  uhexen2-zmb3.
          #
          # `release` stages three of these files for the player to copy --
          # data1/progs.dat, data1/progs2.dat and portals/progs.dat, and not
          # hw/ or siege/ (uhexen2-8qp3).  See docs/GAMECODE.md for the licence
          # position, the precedence trace and the install path.
          #
          # All four trees, not just h2, because a fix lands in h2 and
          # portals at once, and hw and siege must keep compiling to what
          # they are (frozen, #767) -- gating only h2 would let the others
          # break silently, which is the exact failure this output exists to
          # stop.  They are seconds each and need only jshexen2-hcc and
          # hcc-hw.
          gamecode = pkgs.stdenvNoCC.mkDerivation {
            pname = "hexenwail-gamecode";
            inherit version;

            src = gamecodeSrc;

            nativeBuildInputs = [
              self.packages.${system}.jshexen2-hcc
              self.packages.${system}.hcc-hw
              pkgs.python3
            ];

            dontConfigure = true;

            # Both compilers write the .dat where progs.src's first token
            # says, plus files.dat beside it, so they need a writable tree.
            # stdenv's unpack already gave us one (the store copy is
            # chmod u+w), hence no extra copy here.
            #
            # h2 and portals are compiled by upstream jsHexen2-hcc, run from
            # inside each tree (#796).  Not with -src: upstream puts that
            # path into every function's file name in the string table, so
            # the bytes would depend on where the tree sits.  Upstream has
            # no -os, so each "" literal gets its own nonzero string offset,
            # as Raven's HCC gave it; the 2026-12-13 gamecode/README entry
            # lists what that changes.  Upstream never fails a build on a
            # warning, so each run's warnings are collected here and the
            # checkPhase compares them with an allowlist.
            #
            # h2 alone omits -oi/-on: per gamecode/COMPILE those two make the
            # engine warn when loading pre-existing Hexen II saves.  The other
            # trees have no such legacy to protect.
            #
            # hw and siege are compiled by hcc-hw, the compiler of the #706
            # audit: HexenWorld game code is frozen for server compatibility
            # (#767), see hcc-hw above.  Their two lines must not change.
            buildPhase = ''
              runHook preBuild

              warnings=$TMPDIR/hcc-warnings
              : > "$warnings"
              js() {
                local image=$1; shift
                local log
                log=$TMPDIR/$(printf %s "$image" | tr / _).log
                jshexen2-hcc -quiet "$@" > "$log" 2>&1 || {
                  cat "$log" >&2
                  exit 1
                }
                cat "$log"
                # "imp.hc(1028) : warning : ..." -> "h2/progs.dat imp.hc : warning : ..."
                grep ' : warning : ' "$log" \
                  | sed -E "s|^([^(]+)\([0-9]+\)|$image \1|" >> "$warnings" || true
              }
              (cd gamecode/hc/h2      && js h2/progs.dat)
              (cd gamecode/hc/h2      && js h2/progs2.dat -name progs2.src)
              (cd gamecode/hc/portals && js portals/progs.dat -oi -on)
              hcc-hw -src gamecode/hc/hw    -os -oi -on
              hcc-hw -src gamecode/hc/siege -os -oi -on

              runHook postBuild
            '';

            # A savegame stores entity state by field NAME and carries no
            # fingerprint of the gamecode that wrote it, so an image whose
            # field set has drifted loads a stale save successfully and
            # silently missing state (uhexen2-acew).  The engine warns at load
            # time; this refuses to ship the divergence in the first place.
            #
            # The golden tables pin the field set against a checked-in copy,
            # because the image that matters most cannot be in the build:
            # Raven's retail PROGS.DAT is unfree and lives only in the player's
            # install.  As of 2026-08-15 h2.fields is exactly what retail
            # produces -- 497 fields, zero diff -- which is what makes
            # sv_gamecode 0 and 1 interchangeable.
            #
            # portals is checked separately against its own golden rather than
            # against h2: it is a different campaign in its own gamedir with
            # its own 511-field layout, and no savegame crosses between them.
            # hw and siege are HexenWorld images with no savegames of this
            # kind, so their field sets are not gated here; the freeze gate
            # below pins them along with everything else.
            doCheck = true;
            checkPhase = ''
              runHook preCheck

              # HexenWorld game code is frozen (#767): existing servers run it,
              # so hw and siege must keep doing what they do.  Each image is
              # reduced to per-function hashes of its normalized code (fields,
              # saved globals and progdefs CRC too) and compared with the
              # recorded baseline.  A comment or a restamp passes; a change
              # to what the code does fails here.  Regenerating a baseline
              # needs the maintainer's sign-off; see tools/hw_freeze.py.
              python3 tools/hw_freeze.py check \
                gamecode/hc/hw/hwprogs.dat gamecode/fieldsets/hw.frozen
              python3 tools/hw_freeze.py check \
                gamecode/hc/siege/hwprogs.dat gamecode/fieldsets/siege.frozen

              python3 tools/check_progs_fields.py \
                --golden gamecode/fieldsets/h2.fields \
                gamecode/hc/h2/progs.dat gamecode/hc/h2/progs2.dat

              python3 tools/check_progs_fields.py \
                --golden gamecode/fieldsets/portals.fields \
                gamecode/hc/portals/progs.dat

              # Every warning upstream's compiler prints for h2 and portals,
              # by image, file and message.  The "(line)" after the file is
              # dropped so an edit elsewhere in the file does not trip it;
              # client.hc's messages still name a line.  A new warning fails
              # the build: a warning nobody reads finds nothing.  Each entry here has a verdict in
              # the 2026-12-13 gamecode/README entry; fix the source or add
              # one with its verdict.
              #   imp.hc   callback field: benign, see that entry.
              #   client.hc overlapping case ranges: benign, first one wins.
              cat > "$TMPDIR/hcc-warnings.allowed" <<'EOF'
              h2/progs.dat imp.hc : warning : callback field supplies no arguments but the handler expects 2
              h2/progs2.dat imp.hc : warning : callback field supplies no arguments but the handler expects 2
              portals/progs.dat client.hc : warning : overlapping case range (previous case on line 798). The first matching case wins
              portals/progs.dat client.hc : warning : overlapping case range (previous case on line 801). The first matching case wins
              portals/progs.dat client.hc : warning : overlapping case range (previous case on line 804). The first matching case wins
              portals/progs.dat imp.hc : warning : callback field supplies no arguments but the handler expects 2
              EOF
              if ! diff -u "$TMPDIR/hcc-warnings.allowed" \
                     <(LC_ALL=C sort "$TMPDIR/hcc-warnings"); then
                echo "ERROR: jshexen2-hcc's warnings for h2/portals changed (diff above," >&2
                echo "       - allowed, + printed).  Fix the source, or give the new" >&2
                echo "       warning a verdict in gamecode/README and allow it here." >&2
                exit 1
              fi

              # The three single-player images, pinned to the bytes the #796
              # audit (gamecode/README, 2026-12-13) compared with the images
              # our own hcc built.  Any change to h2 or portals source, or a
              # jshexen2-hcc bump, changes them: check what the new image
              # does (tools/hw_freeze.py diff, tools/hcc_share_check.py,
              # check_progs_fields), then update the hash it prints here.
              # A jshexen2-hcc bump also moves gamecode-jshexen2's pin.
              while read -r want p; do
                got=$(sha256sum "$p" | cut -d' ' -f1)
                if [ "$got" != "$want" ]; then
                  echo "ERROR: $p is $got, pinned $want." >&2
                  echo "       See the comment above this check before updating the pin." >&2
                  exit 1
                fi
              done <<'EOF'
              5fd7316726f70ff7b24aaa085297e0b28c27cd67e0cbfb04af4b35b282b95439 gamecode/hc/h2/progs.dat
              43d6c573da295d747615dc0f7274e8b51913e22fa86914a707f24075d594e966 gamecode/hc/h2/progs2.dat
              df5ecbe41b12d790966d91e6722334c93d06673cc4ae2c8b7e2385243e060453 gamecode/hc/portals/progs.dat
              EOF

              # Our engine loads version 6 and 7 progs, Raven's only version
              # 6.  jshexen2-hcc writes only version 6 and refuses a tree
              # past its 65536 globals, but hcc-hw, like our hcc, switches
              # to version 7 by itself, and nothing else would notice.
              # Upstream's shared temporaries keep portals at about 12600
              # globals.
              for p in gamecode/hc/h2/progs.dat gamecode/hc/h2/progs2.dat \
                       gamecode/hc/portals/progs.dat \
                       gamecode/hc/hw/hwprogs.dat gamecode/hc/siege/hwprogs.dat; do
                v=$(python3 -c 'import struct, sys; print(struct.unpack("<i", open(sys.argv[1], "rb").read(4))[0])' "$p")
                if [ "$v" != 6 ]; then
                  echo "ERROR: $p is progs version $v, not 6." >&2
                  exit 1
                fi
              done

              # The marker PR_ClassifyGamecode() looks up to tell our gamecode
              # apart from Raven's (uhexen2-8r3e).  Losing it does not fail a
              # build or a map load -- the engine simply reports our own progs
              # as "Third-party" -- so nothing else would ever notice.  The
              # realistic ways to lose it are dropping ident.hc from a
              # progs.src or renaming the function, and both are caught here.
              #
              # This gate cannot see the engine's half of the contract:
              # GAMECODE_SENTINEL lives in engine/h2shared/pr_edict.c, which is
              # deliberately not an input to this derivation (uhexen2-r32l), so
              # the name is repeated below rather than shared.  A three-way
              # rename still needs a human.
              # ANCHORED.  qcdis --list takes a regex and applies re.search, so
              # a bare name also matches HexenwailGamecodeXX and any other
              # superstring -- which is exactly the rename this gate exists to
              # catch, and it passed until the anchors went in.
              # The stamp is a hand-typed constant, so the real hazard is not a
              # typo but a gamecode change that forgets to restamp -- leaving a
              # confident wrong date, which is worse than no date at all.  The
              # fork's policy is already that every divergence gets a dated
              # gamecode/README entry, so requiring the two to agree makes the
              # build fail at exactly the moment a change is recorded without
              # restamping.  Fork entries are "YYYY-MM-DD [uhexen2-xxxx]:"; the
              # pre-fork history uses "(1.29c)"-style parens and is not matched.
              #
              # Checking every single-player image against that one expected
              # value also gets "all three agree" for free -- one tree
              # restamped and the others not would ship images claiming
              # different revisions, with the engine reporting whichever the
              # player happened to load.
              newest=$(grep -oE '^[0-9]{4}-[0-9]{2}-[0-9]{2} \[' gamecode/README \
                       | cut -c1-10 | sort -r | head -1 | tr -d -)
              if [ -z "$newest" ]; then
                echo "ERROR: no dated fork entry found in gamecode/README." >&2
                exit 1
              fi
              want="HexenwailGamecode_$newest"

              #
              # hw and siege are frozen (#767) and only need a marker no newer
              # than the newest entry: their stamp says when their code last
              # changed, so an h2 or portals entry asks for no edit to them.
              for p in gamecode/hc/h2/progs.dat gamecode/hc/h2/progs2.dat \
                       gamecode/hc/portals/progs.dat \
                       gamecode/hc/hw/hwprogs.dat gamecode/hc/siege/hwprogs.dat; do
                got=$(python3 tools/qcdis.py "$p" \
                        --list '^HexenwailGamecode_[0-9]{8}$' | awk '{print $1}')
                if [ -z "$got" ]; then
                  echo "ERROR: $p carries no HexenwailGamecode_YYYYMMDD marker." >&2
                  echo "       See gamecode/hc/*/ident.hc and its progs.src entry." >&2
                  exit 1
                fi
                # Exactly one marker, eight digits: the numeric test below
                # would otherwise error out and read as "not newer".
                if ! printf '%s\n' "$got" | grep -qxE 'HexenwailGamecode_[0-9]{8}' \
                   || [ "$(printf '%s\n' "$got" | wc -l)" -ne 1 ]; then
                  echo "ERROR: $p carries more than one marker or a malformed one:" >&2
                  echo "       $got" >&2
                  exit 1
                fi
                case $p in
                  gamecode/hc/hw/*|gamecode/hc/siege/*)
                    if [ "''${got#HexenwailGamecode_}" -gt "$newest" ]; then
                      echo "ERROR: $p is stamped $got, after the newest" >&2
                      echo "       gamecode/README entry ($newest)." >&2
                      exit 1
                    fi
                    continue ;;
                esac
                if [ "$got" != "$want" ]; then
                  echo "ERROR: $p is stamped $got but the newest" >&2
                  echo "       gamecode/README entry is dated $newest." >&2
                  echo "       Restamp gamecode/hc/{h2,portals}/ident.hc, or date the entry." >&2
                  exit 1
                fi
              done

              runHook postCheck
            '';

            # Laid out as gamedirs under a basedir, matching packages.demodata,
            # so the tree can be dropped straight onto an install:
            #   cp -r result/share/hexenwail/data1/. ~/.hexen2/data1/
            #
            # hw/ and siege/ are HexenWorld progs and this fork builds no
            # HexenWorld engine, so they are compile-gate artefacts today.
            # They are installed anyway rather than discarded: a HexenWorld
            # server operator can use them, and dropping them would invite
            # someone to "simplify" the build steps that produce them.
            installPhase = ''
              runHook preInstall

              install -Dm644 gamecode/hc/h2/progs.dat \
                gamecode/hc/h2/progs2.dat -t $out/share/hexenwail/data1
              install -Dm644 gamecode/hc/portals/progs.dat \
                -t $out/share/hexenwail/portals
              install -Dm644 gamecode/hc/hw/hwprogs.dat \
                -t $out/share/hexenwail/hw
              install -Dm644 gamecode/hc/siege/hwprogs.dat \
                -t $out/share/hexenwail/siege
              # The HexenWorld client's indexed-print tables (#214).  No pak
              # ships them and their indices are not Hexen II's, so the
              # client falls back to these copies (cl_hw.c HWCL_LoadStrings).
              install -Dm644 gamecode/res/hw/strings.txt \
                -t $out/share/hexenwail/hw
              install -Dm644 gamecode/res/siege/strings.txt \
                -t $out/share/hexenwail/siege

              runHook postInstall
            '';

            meta = with pkgs.lib; {
              description = "Hexen II gamecode (progs.dat) built from the HexenC sources";
              longDescription = ''
                The uHexen2 HexenC gamecode compiled to progs bytecode:
                progs.dat and progs2.dat for Hexen II and progs.dat for the
                Portal of Praevus mission pack with jsHexen2-hcc, and
                hwprogs.dat for HexenWorld and Siege with hcc-hw.

                This carries the Hammer of Thyrion gamecode fixes through
                1.29c plus Hexenwail's own, none of which are in the retail
                1997 progs.dat that players otherwise run.

                Release bundles stage the Hexen II and Portals files under
                gamecode/ for the player to copy; hw/ and siege/ are built as a
                compile gate only and are not shipped. To install from a source
                checkout instead:

                  nix build .#gamecode
                  cp result/share/hexenwail/data1/progs.dat ~/.hexen2/data1/

                See docs/GAMECODE.md before doing so -- a mod's own progs.dat
                takes precedence, but a stale copy in data1/ is invisible and
                permanent until removed by hand.
              '';
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.linux;
              maintainers = [ ];
            };
          };

          # jsHexen2-hcc, the HexenC compiler jsHexen2-progs is written for
          # (GitHub #731).  It compiles the jsHexen2 variant below and, since
          # #796, our own h2 and portals trees in packages.gamecode, consumed
          # as-is: one compiler for the single-player gamecode, with fixes
          # reported upstream (#792) instead of ported into our fork.  hw and
          # siege stay on hcc-hw.  utils ships it beside our frozen hcc.
          #
          # It was first brought in for the variant because upstream's
          # source at 9b682a6 did not build with our hcc then (no "\\"
          # escape, ".float fld" parameters made new fields; #740 fixed
          # both), and upstream's README names jsHexen2-hcc as the
          # compiler, so building with it is what "unmodified" means for
          # the variant.  A bump changes four pinned images (the three in
          # packages.gamecode and the variant's) and needs one audit
          # covering all of them, as #796's did.  Pinned at 1.0.6.  1.0.3
          # fixed the three miscompiles we reported upstream (jsHexen2-hcc
          # issues #1 to #3: temporaries across recursion, arguments 3+
          # overwritten by a later call, field parameters named like fields),
          # 1.0.4 the next two (#4, #5: a parameter named like a global, or
          # a vector whose component name is taken, shifted later arguments).
          # 1.0.6 reads builtin numbers exactly and rejects #0 and negative
          # ones (#6, a builtin given a different entry point per build); it
          # changed only the version stamp in our four images.
          #
          # Built from source, unpatched.  The tree is written for MSVC, so
          # two things are supplied from outside it: -std=gnu89, because its
          # `typedef enum { false, true } qboolean` is not valid C23, and
          # strcmpi as strcasecmp.  Its sources #include "hcc.h" etc. while
          # the files are HCC.H-cased, so the build adds lowercase links.
          # Checked against upstream's own win32 hcc.exe (v1.0.6 release,
          # run under Wine): both compile fbbfb36 to the same bytes.
          jshexen2-hcc = pkgs.stdenv.mkDerivation {
            pname = "jshexen2-hcc";
            version = "1.0.6";

            src = pkgs.fetchFromGitHub {
              owner = "KoMiKoZa";
              repo = "jsHexen2-hcc";
              rev = "8488abe9dd52cd0af4420abe15ef938a70e033fe";	# v1.0.6
              hash = "sha256-NlCLXD0f1fItNuiBTihUMuJHwrTwtlDN9hfTQelJcYY=";
            };

            dontConfigure = true;
            buildPhase = ''
              runHook preBuild
              for f in *.H; do
                l=$(printf %s "$f" | tr A-Z a-z)
                [ -e "$l" ] || ln -s "$f" "$l"
              done
              $CC -std=gnu89 -O2 -w -Dstrcmpi=strcasecmp -o hcc \
                -x c hcc.C -x c PR_COMP.C -x c PR_LEX.C -x c CMDLIB.C \
                -x c expr.c -x c stmt.c -lm
              runHook postBuild
            '';
            installPhase = ''
              runHook preInstall
              install -Dm755 hcc $out/bin/jshexen2-hcc
              runHook postInstall
            '';

            meta = with pkgs.lib; {
              description = "jsHexen2's HexenC compiler (HCC), which builds the bundled Hexen II and Portal of Praevus gamecode and the jsHexen2 variant";
              homepage = "https://github.com/KoMiKoZa/jsHexen2-hcc";
              license = licenses.gpl2Only;
              platforms = platforms.linux;
              mainProgram = "jshexen2-hcc";
            };
          };

          # jsHexen2-progs' gamecode, built unmodified: sv_gamecode 3
          # (GitHub #731, #164).  Its own package so packages.gamecode, its
          # hcc and its gates stay exactly as they are, and the bundled
          # outputs compose this in beside it.
          #
          # The source is fetched at the commit the gamecode/vendor submodule
          # pins, not read through the submodule: a flake fetched by git URL
          # or github: carries no submodule content, and `nix build .#default`
          # has to work from one.  tools/test_gamecode_variant.py keeps this
          # rev, the submodule pointer and gamecode/vendor/REVIEWED equal --
          # one pointer, meaning both "our trees are synced to here" and
          # "the variant ships this" (gamecode/vendor/README.md).
          #
          # One tree, portals/, whose progs.dat plays both the original
          # campaign and Portal of Praevus and needs pak3.pak.  It installs
          # as variants/jshexen2/portals/progs.dat; the engine runs it in the
          # portals gamedir (so the vanilla campaign gets it through
          # -portals) and falls back to our flat data1 copy elsewhere.
          #
          # Built as upstream's README says (cd portals; hcc), with
          # Progs.src named because Linux is case-sensitive.  Upstream's
          # files are Windows-cased (SUBS.hc, Ai.hc) while Progs.src names
          # them in lowercase; the build copies each one under the name
          # Progs.src uses.  No file content changes.
          gamecode-jshexen2 = let
            rev = "af9be569e2c713c44a143a4980b79dc860df3ac9";
            checkSrc = let root = toString ./.; in pkgs.lib.cleanSourceWith {
              name = "jshexen2-check-src";
              src = ./.;
              filter = path: type:
                let rel = pkgs.lib.removePrefix (root + "/") (toString path);
                in builtins.elem rel [
                  "tools" "tools/qcdis.py" "tools/check_progs_fields.py"
                  "gamecode" "gamecode/fieldsets" "gamecode/fieldsets/portals.fields"
                ];
            };
          in pkgs.stdenvNoCC.mkDerivation {
            pname = "hexenwail-gamecode-jshexen2";
            version = builtins.substring 0 7 rev;

            src = pkgs.fetchFromGitHub {
              owner = "KoMiKoZa";
              repo = "jsHexen2-progs";
              inherit rev;
              hash = "sha256-M4Qm9ni3LYGKWpWTrVU13s9xUbki57mIBDS+o6T4wWk=";
            };

            nativeBuildInputs = [ self.packages.${system}.jshexen2-hcc pkgs.python3 ];
            dontConfigure = true;

            buildPhase = ''
              runHook preBuild
              cd portals
              for f in $(grep -oE '^[A-Za-z0-9_]+\.hc' Progs.src); do
                [ -e "$f" ] && continue
                m=$(ls | grep -ix -- "$f")
                if [ -z "$m" ]; then
                  echo "ERROR: Progs.src names $f and no file matches it." >&2
                  exit 1
                fi
                cp -- "$m" "$f"
              done
              jshexen2-hcc -name Progs.src
              cd ..
              runHook postBuild
            '';

            # Two gates.  The field set must be our portals one exactly
            # (511 fields): a savegame stores entity state by field name, so
            # a variant that moved a field would drop state silently when a
            # player crosses between sv_gamecode 1 and 3 (uhexen2-acew).
            # Upstream's README promises "no entity fields are added or
            # reordered"; this holds it to that.
            #
            # And the bytes are pinned: the sha256 below is the file the
            # #162 audit compared, byte-identical to upstream's own win32
            # hcc.exe output for this commit.  Bumping the rev means redoing
            # that audit, and this makes it impossible to forget.
            doCheck = true;
            checkPhase = ''
              runHook preCheck
              python3 ${checkSrc}/tools/check_progs_fields.py \
                --golden ${checkSrc}/gamecode/fieldsets/portals.fields \
                portals/progs.dat
              want=c211567a52f70afdc143213bb285236679ce13fe1aad5e7c998d9fd8598290d0
              got=$(sha256sum portals/progs.dat | cut -d' ' -f1)
              if [ "$got" != "$want" ]; then
                echo "ERROR: jsHexen2 progs.dat is $got, expected $want." >&2
                echo "       A new rev needs the #162 audit redone; see" >&2
                echo "       docs/BUNDLED_GAMECODE.md, then update this hash." >&2
                exit 1
              fi
              runHook postCheck
            '';

            installPhase = ''
              runHook preInstall
              d=$out/share/hexenwail/variants/jshexen2
              install -Dm644 portals/progs.dat -t $d/portals
              install -Dm644 LICENSE $d/LICENSE
              {
                echo "jsHexen2-progs, built unmodified for Hexenwail (sv_gamecode 3)."
                echo "Source:   https://github.com/KoMiKoZa/jsHexen2-progs commit ${rev}"
                echo "Compiler: https://github.com/KoMiKoZa/jsHexen2-hcc v1.0.6 (8488abe)"
                echo "GPL v2 (LICENSE).  portals/progs.dat plays the original campaign"
                echo "and Portal of Praevus, and needs Portal of Praevus data (pak3.pak)."
              } > $d/SOURCE.txt
              runHook postInstall
            '';

            meta = with pkgs.lib; {
              description = "jsHexen2-progs gamecode, unmodified, as Hexenwail's sv_gamecode 3 variant";
              homepage = "https://github.com/KoMiKoZa/jsHexen2-progs";
              license = licenses.gpl2Only;
              platforms = platforms.linux;
            };
          };

          # OpenGL version for standard FHS Linux systems (non-NixOS)
          # Bundles shared libraries so it runs on any distro without nix
          linux-fhs = let
            nixosPkg = self.packages.${system}.nixos;
            # TimGM6mb (Tim Brechbill, GPL-2, ~6 MB) — small enough to bundle in
            # a downloadable release, unlike FluidR3 (~142 MB).  Same soundfont
            # the Flatpak ships.  Debian upstream tarball; hash is the tarball's.
            # deb.debian.org serves only what is currently in the archive, so
            # that URL 404s the moment this package is superseded or dropped —
            # and it would take the release build with it.  snapshot.debian.org
            # is Debian's permanent archive and keeps the 1.3 tarball at a
            # fixed timestamp forever.  fetchurl tries each URL in order and
            # the result is content-addressed by the hash below, so the mirror
            # can only ever serve the same bytes (verified: the snapshot copy
            # hashes identically).  Same primary/fallback approach already used
            # for the Xiph downloads in the Flatpak manifest.  uhexen2-bbul.
            timgmTar = pkgs.fetchurl {
              urls = [
                "https://deb.debian.org/debian/pool/main/t/timgm6mb-soundfont/timgm6mb-soundfont_1.3.orig.tar.gz"
                "https://snapshot.debian.org/archive/debian/20240101T000000Z/pool/main/t/timgm6mb-soundfont/timgm6mb-soundfont_1.3.orig.tar.gz"
              ];
              sha256 = "af8f3a00e416dfb262bcaa904a1c84df04a51b72bbc1313aed012bc754bdf99b";
            };
            # nixpkgs builds SDL3 with SDL_DEPS_SHARED off, which turns every
            # optional backend -- X11 and its extensions, Wayland, libdecor,
            # JACK, PipeWire, PulseAudio, libusb -- into a hard DT_NEEDED.
            # Right on NixOS, where dlopen cannot find a library by soname;
            # wrong for a download, where a host missing any one of them then
            # cannot start the game at all.  Upstream's default dlopens them,
            # so a missing backend only disables that backend.  GitHub #424.
            sdl3Portable = sdl3Patched.overrideAttrs (old: {
              cmakeFlags = map (f: if f == "-DSDL_DEPS_SHARED:BOOL=FALSE"
                                   then "-DSDL_DEPS_SHARED:BOOL=TRUE" else f)
                               old.cmakeFlags;
              # SDL's own tests init subsystems, which with dlopened backends
              # find nothing to open inside the build sandbox.
              doCheck = false;
            });
            # Taken from each package's library output (lib.getLib): the
            # default output of libsndfile and flac is "bin", so "${pkg}/lib"
            # silently bundled neither.
            runtimeLibs = map pkgs.lib.getLib (with pkgs; [
              sdl3Portable
              libvorbis
              libogg
              fluidsynthPortable
              libxmp
              opusfile
              libopus
              alsa-lib
            ]);
            # What a download may assume the host provides: glibc, the C++
            # runtime every desktop distro carries, and the GL driver, which
            # must come from the host (bundling it would bind the game to the
            # builder's GPU stack).  Anything else NEEDed must be in lib/;
            # the check at the end of the build fails otherwise.  GitHub #424.
            hostLibs = [
              "ld-linux-x86-64.so.2" "libc.so.6" "libm.so.6" "libdl.so.2"
              "libpthread.so.0" "librt.so.1" "libmvec.so.1"
              "libstdc++.so.6" "libgcc_s.so.1"
              "libGL.so.1" "libGLX.so.0" "libOpenGL.so.0" "libEGL.so.1"
            ];
          in pkgs.runCommand "hexenwail-linux-fhs-${nixosPkg.version}" {
            nativeBuildInputs = [ pkgs.patchelf pkgs.binutils ];
          } ''
            mkdir -p $out/bin $out/lib

            cp ${nixosPkg}/bin/hexenwail $out/bin/hexenwail
            chmod +w $out/bin/hexenwail

            # Bundle a GM soundfont next to the binary so MIDI music works on
            # machines with no system soundfont (the compile-time SOUNDFONT_PATH
            # points into /nix/store, which is absent off-NixOS).  find_soundfont
            # probes <exe dir>/soundfont.sf2 first.
            tar xzf ${timgmTar}
            cp -L timgm6mb-soundfont_1.3/TimGM6mb.sf2 $out/bin/soundfont.sf2

            # Bundle shared libraries
            for lib in ${pkgs.lib.concatMapStringsSep " " (l: "${l}/lib") runtimeLibs}; do
              for so in "$lib"/*.so "$lib"/*.so.*; do
                [ -e "$so" ] && cp -nL "$so" $out/lib/ 2>/dev/null || true
              done
            done
            chmod +w $out/lib/*
            # opusfile's URL-streaming companion: nothing links it (the engine
            # needs libopusfile only), and it would drag OpenSSL in.
            rm -f $out/lib/libopusurl.so*

            # Set FHS interpreter and relative rpaths
            patchelf \
              --set-interpreter /lib64/ld-linux-x86-64.so.2 \
              --set-rpath "\$ORIGIN/../lib" \
              $out/bin/hexenwail
            for so in $out/lib/*.so $out/lib/*.so.*; do
              [ -f "$so" ] && patchelf --set-rpath "\$ORIGIN" "$so" 2>/dev/null || true
            done

            # Every DT_NEEDED in the bundle must be bundled or a host library
            # (hostLibs above).  GitHub #424.
            missing=""
            for f in $out/bin/hexenwail $out/lib/*.so*; do
              [ -f "$f" ] || continue
              for n in $(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
                case " ${pkgs.lib.concatStringsSep " " hostLibs} " in *" $n "*) continue ;; esac
                [ -e "$out/lib/$n" ] && continue
                missing="$missing $(basename "$f")->$n"
              done
            done
            if [ -n "$missing" ]; then
              echo "linux-fhs: NEEDED neither bundled nor a host library:$missing" >&2
              exit 1
            fi
            # libsndfile left the bundle on purpose (GitHub #168); a dependency
            # that brings it back should fail here, not ship.
            # A loop, not `ls glob`: the builder runs with nullglob, so an
            # unmatched glob expands to nothing and `ls` lists the cwd instead.
            for f in $out/lib/libsndfile.so*; do
              if [ -e "$f" ]; then
                echo "linux-fhs: libsndfile is bundled again (see fluidsynthPortable)" >&2
                exit 1
              fi
            done
          '';


          # Windows 64-bit build.  Ships with its debug symbols kept, which is
          # a deliberate choice rather than an oversight: -g does not affect
          # codegen (verified -- .text hashes identical with and without it),
          # and the loader never maps DWARF sections, so players get exactly
          # the same machine code at exactly the same speed.  The only cost is
          # ~4.2 MB of download.
          #
          # Paying that once means there is no second "debug build" to talk
          # anyone into downloading: every crash any player ever hits comes
          # back as a report naming source files and line numbers.  A separate
          # symbol build was built first and dropped for exactly that reason.
          # uhexen2-hger.
          win64 = pkgsCross64.stdenv.mkDerivation {
            # Explicit `name` rather than pname+version, to fix the build-log
            # prefix.  nixpkgs always appends the host triple on cross builds
            # (make-derivation.nix, `hostSuffix`) — there is no opt-out — but
            # *where* it lands depends on which attrs you set:
            #
            #   pname+version -> hexenwail-x86_64-w64-mingw32-0.7.9-beta.r9
            #   name          -> hexenwail-win64-0.7.9-beta.r9-x86_64-w64-mingw32
            #
            # nix's log prefix truncates at the first "-<digit>" component, so
            # the first form logs as "hexenwail-x86_64-w64-mingw32>" (reads as
            # a typo: 64, 64, 32) and the second as "hexenwail-win64>".
            # The store path is longer either way; the prefix is what we want.
            name = "hexenwail-win64-${version}";

            src = filteredSrc;

            # glslang is the build machine's (pkgs, not pkgsCross64): the
            # SDL_GPU backend's SPIR-V is compiled at build time and linked
            # into the .exe (#340 decision 6).  So is shadercross, which
            # turns that SPIR-V into the DXIL the .exe also carries, for
            # SDL_GPU's D3D12 driver (#340 P7b); the Linux client has no
            # D3D12 and does not take it.
            nativeBuildInputs = (with pkgs; [
              cmake
              pkg-config
              removeReferencesTo
              glslang
            ]) ++ [ self.packages.${system}.sdl3-shadercross ]
              ++ rustCrossWin64.nativeBuildInputs;
            inherit (rustCrossWin64) depsBuildBuild;

            buildInputs = with pkgsCross64; [
              windows.pthreads
              libvorbis      # Ogg Vorbis codec
              libogg         # Ogg container (shared by vorbis + opus)
              libxmp         # XMP tracker music codec
              opusfile       # Opus codec support
            ];

            # CMake is in engine subdirectory
            preConfigure = ''
              cd engine
            '';

            cmakeFlags = [
              "-DUSE_CODEC_VORBIS=ON"
              "-DUSE_CODEC_OPUS=ON"
              "-DUSE_CODEC_XMP=ON"
              "-DUSE_DEBUGINFO=ON"
              # the patched SDL3 (sdl3PatchedWin64), not the vendored copy
              "-DWIN_SDL3_INCLUDE_DIR=${pkgs.lib.getDev sdl3PatchedWin64}/include"
              "-DWIN_SDL3_LIBRARY=${pkgs.lib.getLib sdl3PatchedWin64}/lib/libSDL3.dll.a"
            ];

            # Tidy the paths the DWARF we now ship records.  Mapping the
            # source root makes a crash report read
            # "/hexenwail/engine/hexen2/cl_parse.c" instead of exposing the
            # build sandbox, and -gno-record-gcc-switches drops the
            # DW_AT_producer command line, which is just the -I flags.
            #
            # The replacement must stay absolute (leading slash).  Mapping to
            # a bare "hexenwail" makes every DW_AT_name look relative, and
            # addr2line then joins it onto DW_AT_comp_dir -- which was mapped
            # the same way -- yielding the doubled nonsense
            # "hexenwail/engine/build/hexenwail/engine/hexen2/cl_parse.c".
            #
            # -fdebug-prefix-map rather than -ffile-prefix-map on purpose: the
            # latter also rewrites __FILE__, which would change the text of
            # Sys_Error messages.  Note this only renames the /nix/store
            # prefix -- the store hashes survive it, which is what postFixup
            # below has to deal with.  uhexen2-hger.
            env.NIX_CFLAGS_COMPILE = builtins.concatStringsSep " " [
              "-gno-record-gcc-switches"
              "-fdebug-prefix-map=/nix/store=/nixpkgs"
              "-fdebug-prefix-map=/build/source=/hexenwail"
            ];

            installPhase = ''
              runHook preInstall

              mkdir -p $out/bin

              # Install the Windows executable
              install -Dm755 bin/hexenwail.exe $out/bin/hexenwail.exe

              # Dr. MinGW's post-mortem handler.  engine/hexen2/sys_win.c
              # LoadLibraryA()s exchndl.dll as the first thing WinMain does,
              # so shipping these four DLLs is the entire crash-reporting
              # setup -- a crash drops a symbolized hexenwail.RPT next to the
              # binary without the player installing a debugger.  uhexen2-hger.
              install -Dm755 ${drmingw}/bin/*.dll -t $out/bin/

              # Install DLLs from build output (MinGW runtime)
              for dll in bin/*.dll; do
                [ -f "$dll" ] && install -Dm755 "$dll" $out/bin/
              done

              # Bundle SDL3: the patched build it was linked against
              install -Dm755 ${sdl3PatchedWin64.out}/bin/SDL3.dll $out/bin/SDL3.dll

              # Bundle codec DLLs from nix cross-compiled packages
              # libogg exports as "ogg.dll" in nix meson builds
              install -Dm755 ${pkgsCross64.libogg}/bin/libogg.dll $out/bin/ogg.dll
              install -Dm755 ${pkgsCross64.libvorbis}/bin/libvorbis-0.dll $out/bin/
              install -Dm755 ${pkgsCross64.libvorbis}/bin/libvorbisfile-3.dll $out/bin/
              install -Dm755 ${pkgsCross64.opusfile}/bin/libopusfile-0.dll $out/bin/
              install -Dm755 ${pkgsCross64.libopus}/bin/libopus-0.dll $out/bin/
              install -Dm755 ${pkgsCross64.libxmp}/bin/libxmp.dll $out/bin/

              # Bundle MinGW runtime DLLs if present
              for dll in libgcc_s_seh-1.dll libwinpthread-1.dll libstdc++-6.dll; do
                found=$(find ${pkgsCross64.stdenv.cc.cc} -name "$dll" 2>/dev/null | head -1)
                if [ -n "$found" ]; then
                  install -Dm755 "$found" $out/bin/"$dll"
                fi
              done

              runHook postInstall
            '';

            dontStrip = true;
            postFixup = ''
              for f in $out/bin/*.dll; do
                if [ -L "$f" ]; then
                  cp -L "$f" "$f.tmp" && mv "$f.tmp" "$f"
                fi
              done

              # Skip Dr. MinGW's runtime.  dbghelp.dll and dbgcore.dll in that
              # set are redistributed *Microsoft* binaries, and running GNU
              # strip across a signed MS PE is a good way to ship a DLL that
              # no longer loads -- which would silently disable exactly the
              # crash reporting we just added.  All four are shipped stripped
              # upstream anyway, so there is nothing to gain.
              for f in $out/bin/*.dll; do
                case "''${f##*/}" in
                  exchndl.dll|mgwhelp.dll|dbghelp.dll|dbgcore.dll) continue ;;
                esac
                $STRIP -S -p "$f" 2>/dev/null || true
              done

              # GCC bakes the absolute path of every header it read, and of
              # its own include dir, into the DWARF.  A Windows .exe has no
              # runtime dependency on any of them -- but nix scans the output
              # for store hashes, finds those, and concludes otherwise: the
              # closure went from 7.8 MiB to 703 MiB, dragging the mingw
              # toolchain and five -dev outputs behind a binary that links
              # none of them.  Players never see it; the binary cache would
              # eat ~700 MiB per build.
              #
              # remove-references-to overwrites each hash in place with a dead
              # one of the same length, so the PE layout is untouched and the
              # paths become inert text.  Anchoring the scan to the /nixpkgs
              # prefix that -fdebug-prefix-map produces is what keeps it from
              # matching a 32-byte run inside .text and corrupting code.  Our
              # own source paths are not store paths and so are untouched --
              # they are what makes the reports readable.  uhexen2-hger.
              for h in $(grep -oaE '/nixpkgs/[0-9a-df-np-sv-z]{32}-' \
                           $out/bin/hexenwail.exe | cut -d/ -f3 | cut -d- -f1 | sort -u); do
                remove-references-to -t "$NIX_STORE/$h-x" $out/bin/hexenwail.exe
              done
            '';
            # Note hexenwail.exe is deliberately absent from the strip loop above:
            # its DWARF is the payload, not waste.  Stripping it would turn
            # every future crash report back into raw hex addresses.

            meta = with pkgs.lib; {
              description = "Hexenwail - modernized Hexen II engine (OpenGL 4.3, Windows 64-bit)";
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.windows;
              maintainers = [ ];
            };
          };

          # Dedicated server, cross-compiled for Windows.  Its own output
          # because the mingw toolchain is already here for .#win64, and the
          # WIN32 half of the h2ded target has nothing else to prove it builds.
          h2ded-win64 = pkgsCross64.stdenv.mkDerivation {
            # Explicit `name` — see .#win64 above.
            name = "hexenwail-h2ded-win64-${version}";

            src = filteredSrc;

            nativeBuildInputs = (with pkgs; [
              cmake
              pkg-config
            ]) ++ rustCrossWin64.nativeBuildInputs;
            inherit (rustCrossWin64) depsBuildBuild;

            # No buildInputs at all: the Windows server links only ws2_32,
            # winmm, the mingw runtime and the Rust engine archive, and the
            # Windows configure takes SDL3 from oslibs rather than from a
            # package.

            preConfigure = ''
              cd engine
            '';

            # USE_SDL_GPU=OFF: see .#h2ded.
            cmakeFlags = [
              "-DBUILD_DEDICATED=ON"
              "-DUSE_SDL_GPU=OFF"
            ];

            # Only the server target; the client .exe is .#win64's job.
            buildFlags = [ "h2ded" ];

            installPhase = ''
              runHook preInstall

              install -Dm755 bin/h2ded.exe $out/bin/h2ded.exe

              runHook postInstall
            '';

            meta = with pkgs.lib; {
              description = "Hexenwail dedicated server (headless h2ded, Windows 64-bit)";
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.windows;
              maintainers = [ ];
            };
          };

          # Map/model toolchain for Windows.  The tools are plain C linking
          # only the mingw runtime (and ws2_32 for the HexenWorld servers), so
          # like h2ded-win64 this needs no buildInputs.  uhexen2-4xd7.
          utils-win64 = pkgsCross64.stdenv.mkDerivation {
            # Explicit `name` — see .#win64 above.
            name = "hexenwail-utils-win64-${version}";

            src = filteredSrc;

            nativeBuildInputs = [ pkgs.cmake ];

            cmakeFlags = [
              "-DBUILD_ENGINE=OFF"
              "-DBUILD_UTILS=ON"
            ];

            meta = with pkgs.lib; {
              description = "Hexen II map, model and server tools (Windows 64-bit)";
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.windows;
              maintainers = [ ];
            };
          };

          # WebAssembly / Emscripten build.
          #
          # -sUSE_SDL=3 makes emcc download SDL as a "port" at compile time,
          # which the nix sandbox has no network for (GitHub #333).  The fix
          # is to fetch the exact archive the port pins as a fixed-output
          # derivation and hand it to emcc through EMCC_LOCAL_PORTS, which
          # copies a local tree into the port cache instead of downloading.
          # SDL is the only port the build uses (engine/CMakeLists.txt).
          wasm = let
            # Must match tools/ports/sdl3.py in the emscripten below (TAG and
            # HASH).  The sha512 here IS that file's HASH, so a mismatch fails
            # the fetch; preConfigure also checks TAG and names the fix.
            sdl3PortTag = "release-3.4.2";
            sdl3Port = pkgs.fetchurl {
              url = "https://github.com/libsdl-org/SDL/archive/${sdl3PortTag}.zip";
              sha512 = "a17fe538993a3956e0b85fda21e7b431244e803a5facb35bb7a2bfd9ee23f1aac65838ed3225f526b81410cae7c23da7c40693c2e791385281f0764239116bce";
            };
          in pkgs.stdenv.mkDerivation {
            pname = "hexenwail-wasm";
            inherit version;

            src = filteredSrc;

            nativeBuildInputs = with pkgs; [
              emscripten
              cmake
              pkg-config
              nodejs
              sdl3
              rustWasm
              unzip
            ];

            # Emscripten-specific setup.  EM_CACHE must be writable (ports and
            # any missing system libraries are built into it) and absolute
            # (configurePhase cds into build/).  Seed it from the cache nixpkgs
            # prebuilt, so libc and friends are not rebuilt from source.
            # EM_CONFIG is left alone: nixpkgs' own .emscripten is what
            # points emcc at its clang.
            preConfigure = ''
              export EM_CACHE="$TMPDIR/emcache"
              cp -r ${pkgs.emscripten}/share/emscripten/cache "$EM_CACHE"
              chmod -R u+rwX "$EM_CACHE"

              portpy=${pkgs.emscripten}/share/emscripten/tools/ports/sdl3.py
              if ! grep -q "VERSION = '${pkgs.lib.removePrefix "release-" sdl3PortTag}'" "$portpy"; then
                echo "flake.nix: sdl3PortTag (${sdl3PortTag}) no longer matches $portpy." >&2
                echo "Update sdl3PortTag and its sha512 to that file's TAG and HASH." >&2
                exit 1
              fi

              # Writable copy: the port's create() writes SDL_build_config.h
              # into the tree, and copytree keeps the store's read-only mode.
              mkdir -p "$TMPDIR/sdl3-port"
              unzip -q ${sdl3Port} -d "$TMPDIR/sdl3-port"
              chmod -R u+w "$TMPDIR/sdl3-port"
              export EMCC_LOCAL_PORTS="sdl3=$TMPDIR/sdl3-port/SDL-${sdl3PortTag}"
            '';

            # Use Emscripten's CMake toolchain.  A custom configurePhase does
            # not run preConfigure on its own; without this runHook the
            # EM_CACHE / EMCC_LOCAL_PORTS setup above never happens.
            configurePhase = ''
              runHook preConfigure
              mkdir -p build
              cd build
              emcmake cmake \
                -DCMAKE_BUILD_TYPE=Release \
                -DUSE_CODEC_VORBIS=OFF \
                -DUSE_ALSA=OFF \
                -DUSE_SDL3_STATIC=ON \
                -DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE \
                ../engine
            '';

            buildPhase = ''
              emmake make -j1 VERBOSE=1
            '';

            installPhase = ''
              mkdir -p $out
              cp bin/hexenwail.html $out/index.html
              cp bin/hexenwail.js $out/
              cp bin/hexenwail.wasm $out/
              cp bin/hexenwail.worker.js $out/ 2>/dev/null || true
            '';

            meta = with pkgs.lib; {
              description = "Hexenwail - WebAssembly browser build (GL ES 3.0)";
              longDescription = ''
                Hexenwail WebAssembly / Emscripten build for browser gameplay.
                Requires users to provide game data files (pak0.pak, pak1.pak).
                Builds in the sandbox: the SDL3 port is pre-fetched.
              '';
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.linux;
            };
          };

          # Raven's free Nov 1997 three-level demo data, fetched from the
          # uHexen2 project.  The declarative counterpart to `nix run
          # .#get-demo`: same tarball, same sha256, same "keep only data1"
          # rule, but hash-pinned and usable as a store path:
          #
          #   nix build .#demodata
          #   nix run .#default -- -basedir ./result/share/hexenwail
          #
          # DO NOT WIRE THIS INTO ANYTHING WE PUBLISH.  uhexen2-3vmk settled
          # that the only licence shipping with this data is Activision's
          # RETAIL EULA -- it forbids transferring copies, and a search for a
          # demo-specific grant came back empty.  The line that decision draws
          # is: pointing a user at uHexen2's URL is not distribution, serving
          # them the bytes is.  A fetchurl the *user* evaluates stays on the
          # right side of it; a copy in hexenwail.cachix.org would not.  So
          # this output must never be referenced by `release`, never appear in
          # a workflow (ci.yml/release.yml build named packages one by one --
          # keep it that way, and never add a build-everything sweep), and
          # never be pushed to the binary cache.  hydraPlatforms = [] and the
          # unfree licence below are the guards; both are load-bearing.
          #
          # licenses.unfree, deliberately not unfreeRedistributable: the
          # latter asserts a redistribution grant, and per uhexen2-3vmk no
          # such grant is known to exist.  (uhexen2-118f)
          demodata = pkgs.stdenvNoCC.mkDerivation {
            pname = "hexen2-demodata";
            version = "1997-11";

            src = pkgs.fetchurl {
              # mirror:// first so a dead SourceForge mirror rotates instead
              # of failing the build; the direct URL the get_demo scripts use
              # is kept as the last resort.  Content-addressed by the hash, so
              # no mirror can serve different bytes.
              urls = [
                "mirror://sourceforge/uhexen2/Hexen2Demo-Nov.1997/hexen2demo_nov1997-linux-i586.tgz"
                "https://downloads.sourceforge.net/project/uhexen2/Hexen2Demo-Nov.1997/hexen2demo_nov1997-linux-i586.tgz"
              ];
              # Recorded in assets/demo/README.md alongside the provenance.
              hash = "sha256-LfFc3gEot6A25xmV4GjKhT8Tvo4rWRyqwUACXWZkP8A=";
            };

            sourceRoot = "hexen2demo_nov1997";

            dontConfigure = true;
            dontBuild = true;

            # The tarball also carries an i586 Hammer of Thyrion build
            # (glhexen2, hexen2, h2ded, hexen2.svga).  Those are GPL and
            # harmless, but they are a 1997 32-bit engine we have no use for,
            # so only data1 is installed.
            installPhase = ''
              runHook preInstall

              mkdir -p $out/share/hexenwail
              cp -r data1 $out/share/hexenwail/data1

              # Keep the terms with the bytes -- SUBLICENSE.doc is the whole
              # reason this package is marked unfree, so shipping the data
              # without it would hide the one document that matters.
              install -Dm644 SUBLICENSE.doc DEMO.TXT docs/ABOUT \
                -t $out/share/doc/hexen2-demodata

              runHook postInstall
            '';

            # 13 MB over the wire, then a copy; not worth a remote builder.
            preferLocalBuild = true;

            meta = with pkgs.lib; {
              description = "Hexen II three-level demo data (Raven, Nov 1997)";
              longDescription = ''
                The data1/ directory from the free three-level Hexen II demo
                Raven released in November 1997, as repackaged by the
                Hammer of Thyrion (uHexen2) project. Enough content to run
                Hexenwail without a retail copy of the game:

                  nix build .#demodata
                  nix run .#default -- -basedir ./result/share/hexenwail

                Copying data1/ from a GOG, Steam or disc installation over it
                unlocks the full game.

                Hexenwail neither hosts nor relicenses this data: building
                this package downloads it from uHexen2's SourceForge project
                to your machine. See assets/demo/README.md for provenance and
                terms, and the SUBLICENSE.doc installed into share/doc.
              '';
              homepage = "https://sourceforge.net/projects/uhexen2/files/Hexen2Demo-Nov.1997/";
              license = licenses.unfree;
              platforms = platforms.all;
              # Never build this on a shared builder or push it to a cache.
              hydraPlatforms = [ ];
              sourceProvenance = with sourceTypes; [ binaryBytecode ];
            };
          };

          # Release package - builds all platforms together
          release = pkgs.runCommand "hexenwail-release-${version}" {
            meta = with pkgs.lib; {
              description = "Hexenwail - Multi-platform release bundle";
              homepage = "https://github.com/hexenwail/hexenwail";
              license = licenses.gpl2Plus;
              platforms = platforms.linux;
            };
          } ''
            mkdir -p $out/release

            # Linux portable (FHS binary, runs on any distro)
            # lib/ is not optional here: linux-fhs patchelfs the binary to
            # rpath $ORIGIN/../lib and bundles ~36 shared objects there, so
            # shipping bin/ alone produced a "portable" build that resolved
            # its rpath to a directory that did not exist and failed to start
            # on any machine without those libraries system-wide — i.e. on
            # exactly the distros the portable build is for. uhexen2-3aet.
            mkdir -p $out/release/linux-x86_64
            cp -r ${self.packages.${system}.linux-fhs}/bin $out/release/linux-x86_64/
            cp -rL ${self.packages.${system}.linux-fhs}/lib $out/release/linux-x86_64/

            # No linux-x86_64-nixos/ tree.  .#nixos leaves the binary's RPATH
            # pointing at absolute /nix/store paths -- SDL3, libglvnd, ALSA,
            # fluidsynth and glibc itself -- so a copy of it is startable only
            # on a machine that already has those exact store paths, which no
            # download can promise, not even on another NixOS box with a
            # different nixpkgs pin.  Publishing it would ship a binary that
            # fails to launch for everyone who is not the builder.  NixOS users
            # are served by the flake instead: `nix run github:hexenwail/hexenwail`
            # builds against their own nixpkgs and gets correct rpaths.
            # uhexen2-2tia.

            # Windows 64-bit (dereference symlinks so DLLs are real files)
            mkdir -p $out/release/windows-x86_64
            cp -rL ${self.packages.${system}.win64}/bin $out/release/windows-x86_64/

            # Demo fetch helper, beside the binary in every platform dir.
            #
            # The engine's no-data error names this script, and until it
            # shipped here that instruction was answerable only from a source
            # checkout -- i.e. by developers, not by the people who actually
            # hit the error.  It is a downloader, not game content: nothing
            # Raven owns is in this bundle.  uhexen2-49ep.
            install -Dm755 ${self}/scripts/get_demo.sh $out/release/linux-x86_64/get_demo.sh
            install -Dm644 ${self}/scripts/get_demo.ps1 $out/release/windows-x86_64/get_demo.ps1
            install -Dm755 ${self}/scripts/get_demo.cmd $out/release/windows-x86_64/get_demo.cmd

            # Compiled gamecode.  uhexen2-8qp3.
            #
            # One shared directory, not a copy per platform: progs bytecode is
            # platform-independent, so three copies would add ~5.7 MB to the
            # download to say the same thing three times.  The tree under
            # gamecode/ names the gamedirs the files belong to -- data1/ and
            # portals/ -- rather than flattening the three files together, so
            # that wherever they are being copied to, the destination is
            # self-evident.
            #
            # Since uhexen2-xsmc the player copies nothing on either platform:
            # the engine loads this gamecode from beside its own executable.
            # On Windows this very directory is what it finds (release.yml
            # flattens that zip, leaving gamecode/ next to hexenwail.exe, i.e. the
            # first lookup layer); on Linux it finds the per-platform copy
            # installed below.  What survives here is the hand-install case --
            # feeding these files to a DIFFERENT engine -- which is the only
            # remaining reason to copy them anywhere.  gamecode/README.txt
            # frames it that way and says to back up first.
            #
            # Staged, NOT extracted over the player's data1/.
            # Retail ships progs.dat as a LOOSE file and the paks contain no
            # copy of it (verified against a retail install: pak0/pak1/pak3
            # hold zero .dat entries), so an overlay that lands directly in
            # data1/ overwrites the player's only copy of Raven's gamecode,
            # irreversibly and without asking.  On Windows that happens on
            # unzip, before anyone has read a word of documentation.  The
            # copy stays a deliberate act; gamecode/README.txt says to back up
            # first.  docs/GAMECODE.md has the precedence trace behind this.
            #
            # portals/ is not optional.  Priority is mod > portals > data1 and
            # the unit of priority is a whole gamedir, so with the mission pack
            # active a shipped data1/progs.dat is never read -- shipping only
            # h2 would miss every Portals player.
            #
            # hw/ and siege/ progs are built (they gate compile errors) but
            # withheld -- only their strings.txt tables ship, below (#214):
            # no retail HexenWorld bytecode exists to compare them against and
            # this fork builds no HexenWorld engine.  Deferred to uhexen2-nr9l.
            # Named one by one rather than copying the tree so that stays true
            # by construction, and so a vanished path fails the build.
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/data1/progs.dat \
              ${self.packages.${system}.gamecode}/share/hexenwail/data1/progs2.dat \
              -t $out/release/gamecode/data1
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/portals/progs.dat \
              -t $out/release/gamecode/portals
            # The HexenWorld client's string tables (#214) are text, not
            # bytecode: the withholding above is about progs and not these.
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/hw/strings.txt \
              -t $out/release/gamecode/hw
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/siege/strings.txt \
              -t $out/release/gamecode/siege
            # sv_gamecode 3, jsHexen2-progs (GitHub #731), under variants/ so
            # the flat paths above stay what every instruction names.
            cp -r ${self.packages.${system}.gamecode-jshexen2}/share/hexenwail/variants \
              $out/release/gamecode/
            chmod -R u+w $out/release/gamecode/variants

            cat > $out/release/gamecode/README.txt <<'EOF'
Hexenwail compiled gamecode (progs.dat)
=======================================

There is nothing to install.  The engine already loads these.

They are the Hexen II game logic, rebuilt from the HexenC sources in this
project.  They carry bug fixes that are not in Raven's 1997 progs.dat -- most
notably a fix for dropped backpacks silently vanishing in co-op and
deathmatch.  Nothing else in this download changes game behaviour; these files
do.

Hexenwail carries its own copy of them next to the engine and prefers it to
the one in your Hexen II folder.  That is true on Linux and on Windows alike,
straight out of the zip: nothing is copied, nothing of yours is overwritten,
and there is no step you have missed.

So this gamecode/ folder is not a job waiting for you.  On Windows it IS the
copy the engine loads -- it sits beside hexenwail.exe, which is where the engine
looks first.  On Linux the engine loads its own from the platform directory
and this folder is a spare.  Either way, read on only if you want to check
what you are running, turn it off, or use these files somewhere else.

WHICH GAMECODE AM I RUNNING?
----------------------------
The engine says so.  Whenever it loads gamecode it prints one line to the
console naming the exact file:

  Gamecode: progs.dat from <full path to the file> (<version>, file crc <n>)

If that path has gamecode or share/hexenwail in it, you are running ours.  If
it points inside your Hexen II folder, you are running the one that came with
the game.  Quote the whole line in bug reports; the crc identifies the file
exactly, which a filename cannot.

One exception worth knowing: our gamecode is built from the v1.11 sources, so
the engine declines to substitute it on the shareware demo, the OEM release
and mix-and-match installs -- those are different versions of the game.  There
you get the gamecode your install came with, and the line above will say so.

TURNING IT OFF
--------------
Launch the engine with -vanillaprogs.  It then ignores its own copy entirely
and uses whatever gamecode your Hexen II install provides.

Nothing is moved or deleted, so this is a per-launch decision -- drop the
switch and you are back on ours.  Use it when you want Raven's 1997 behaviour,
and when you are reporting a bug and want to say whether it happens both ways.

JSHEXEN2 (variants/jshexen2/)
-----------------------------
variants/jshexen2/portals/progs.dat is jsHexen2-progs by KoMiKoZa, unmodified,
the upstream our own gamecode follows.  Pick it in Options > Game > Gamecode
from (or sv_gamecode 3); it takes effect on the next new game.  It plays both
the original campaign and Portal of Praevus, but only through Portal of
Praevus' game folder: launch with -portals, with portals/pak3.pak installed.
Without that the engine runs our own gamecode instead and says so in the
console.  Its optional redesigns are the jsp_* console variables, all off by
default.  SOURCE.txt in that folder names the exact source and compiler.

RUNNING SOME OTHER GAMECODE
---------------------------
A translation, a balance patch, your own build.

Linux, macOS, BSD -- put it in your Hexen II user directory.  The engine
creates it the first time you run it, and it is where your config and
savegames already live:

  ~/.hexen2/data1/progs.dat
  ~/.hexen2/data1/progs2.dat
  ~/.hexen2/portals/progs.dat

The order is: your user directory beats the engine's own copy, which beats
your Hexen II folder.  ~/.hexen2 is therefore the one place that wins
outright, and it is why a progs.dat dropped into <your Hexen II folder>/data1/
has no effect -- the engine's copy is preferred to it.

Two more reasons it is the right place, both about being able to undo it:

  - Nothing of Raven's is overwritten.  Retail Hexen II keeps progs.dat as a
    loose file and there is NO copy inside pak0.pak/pak1.pak/pak3.pak to fall
    back on, so overwriting it in the game folder cannot be undone.

  - Uninstalling is deleting files you put there yourself, in a directory you
    own.  The game folder is never touched, so there is nothing to restore.

Windows -- there is no user directory, so replace the files inside the
gamecode\ folder beside hexenwail.exe instead:

  gamecode\data1\progs.dat
  gamecode\data1\progs2.dat
  gamecode\portals\progs.dat

Those are our files, not Raven's, so nothing irreplaceable is at risk --
re-extracting the zip puts them back.

USING THESE WITH A DIFFERENT ENGINE
-----------------------------------
This is the one case that calls for copying anything.  The original glhexen2,
or another port, will not know to look beside its own executable, so it wants
the files in the game folder:

  gamecode\data1\progs.dat    ->  <your Hexen II folder>\data1\progs.dat
  gamecode\data1\progs2.dat   ->  <your Hexen II folder>\data1\progs2.dat
  gamecode\portals\progs.dat  ->  <your Hexen II folder>\portals\progs.dat

BACK UP FIRST.  That overwrites Raven's files, and as above no .pak holds a
copy to fall back on, so your backup is the only way back.  Put your existing
data1\progs.dat, data1\progs2.dat and portals\progs.dat somewhere safe before
you copy over them.  To undo it, restore those backups -- nothing else is
needed.

None of this is required to play Hexenwail, and doing it changes what that
other engine runs, not what Hexenwail runs.

Whichever engine you are feeding, copy progs.dat and progs2.dat TOGETHER.
Five maps use progs2.dat and the rest use progs.dat: rider1a, rider2c, meso9,
romeric6 and eidolon -- the boss arenas at the end of each hub, and Eidolon's
lair.  Installing one file without the other leaves the game running new
gamecode on those five maps and 1997 gamecode everywhere else.

Include portals/progs.dat if you have the Portal of Praevus mission pack.
When the mission pack is active it takes priority over data1 completely, so
without this file you get none of the fixes.

WHAT CHANGES
------------
Crusader's Glyph of the Ancients (Portal of Praevus).  The glyph detonates on
whoever touches it for real damage -- 50 in deathmatch, 37 otherwise -- and
that includes YOU, the caster.  Do not walk into your own glyph.

This is Raven's original behaviour, so nothing about the glyph changes if you
are coming from a stock progs.dat.  It is called out because Hexenwail's own
gamecode briefly did something else: builds made from source for a while let
the glyph pass harmlessly through the caster.  That exemption is gone -- it was
never how the game worked.

"Vanilla" now means two things.  A Hexenwail build runs our gamecode unless
you asked otherwise, so it will differ from Raven's in ways that are not
engine bugs.  If you report a bug, paste the Gamecode: line, or say whether
-vanillaprogs changes what you see -- that is the fastest way to tell whether
a problem is ours or Raven's, and it deletes nothing.
EOF

            # The same three files again, this time where the engine finds them
            # by itself.  uhexen2-xsmc.
            #
            # The binary sits at <platform>/bin/hexenwail, so the engine's
            # <exedir>/../share/hexenwail/ lookup resolves to
            # <platform>/share/hexenwail/ -- which is already exactly the
            # layout packages.gamecode installs into, so nothing has to be
            # rearranged to satisfy it.  docs/BUNDLED_GAMECODE.md.
            #
            # Windows gets no equivalent because it needs none: release.yml
            # flattens that zip to a Hexen II-style root, which leaves
            # gamecode/ beside hexenwail.exe and satisfies the engine's first
            # lookup layer, <exedir>/gamecode/, as shipped.
            #
            # An addition, not a move: the staging tree above stays, as the
            # hand-install source gamecode/README.txt points at for feeding a
            # different engine.  (It is NOT what -vanillaprogs falls back to --
            # that switch declines the bundle and takes the player's own
            # install's gamecode.)  ~2.9 MB for the one platform dir.
            # hw/ and siege/ progs are withheld here for the same reason as
            # above; their strings.txt tables ship (#214).
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/data1/progs.dat \
              ${self.packages.${system}.gamecode}/share/hexenwail/data1/progs2.dat \
              -t $out/release/linux-x86_64/share/hexenwail/data1
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/portals/progs.dat \
              -t $out/release/linux-x86_64/share/hexenwail/portals
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/hw/strings.txt \
              -t $out/release/linux-x86_64/share/hexenwail/hw
            install -Dm644 \
              ${self.packages.${system}.gamecode}/share/hexenwail/siege/strings.txt \
              -t $out/release/linux-x86_64/share/hexenwail/siege
            cp -r ${self.packages.${system}.gamecode-jshexen2}/share/hexenwail/variants \
              $out/release/linux-x86_64/share/hexenwail/
            chmod -R u+w $out/release/linux-x86_64/share/hexenwail/variants

            # License files
            mkdir -p $out/release/licenses
            cp ${self}/COPYING $out/release/licenses/COPYING.GPL2 2>/dev/null || \
              echo "GNU General Public License v2.0 or later — see https://www.gnu.org/licenses/gpl-2.0.html" > $out/release/licenses/COPYING.GPL2
            cp ${self}/oslibs/windows/SDL3/LICENSE.txt $out/release/licenses/LICENSE.SDL3
            cp ${self}/oslibs/windows/codecs/COPYING.ogg-vorbis $out/release/licenses/COPYING.ogg-vorbis
            # Dr. MinGW ships in both Windows bundles, so its terms travel too.
            cp ${drmingw}/licenses/* $out/release/licenses/

            # Create a release info file
            cat > $out/release/BUILD_INFO.txt <<EOF
Hexenwail Release Build
Version: ${version}
Built: $(date -u +"%Y-%m-%d %H:%M:%S UTC")

Where things are:
- Windows zip: hexenwail.exe at the top, with its DLLs, get_demo.cmd and
  gamecode/.  Extract it into your Hexen II folder (the one holding data1)
  and run hexenwail.exe from there.
- Linux zip: the engine is linux-x86_64/bin/hexenwail, with its libraries in
  linux-x86_64/lib/ (portable, any distro).  Extract it into your Hexen II
  folder and start it FROM that folder:
      cd "Hexen II" && ./linux-x86_64/bin/hexenwail
  (A tester build may unpack bin/ and lib/ at the top instead; then it is
  ./bin/hexenwail.)

The engine looks for game data in the directory it is started from, not
where the executable is: that is the "basedir is:" line it prints first.
Double-clicking hexenwail.exe starts it in its own folder, so on Windows the
two are the same.  Anywhere else, cd there first or pass -basedir <folder>.

On NixOS, install from the flake rather than from this zip:
  nix run github:hexenwail/hexenwail
That builds against your own nixpkgs, so the binary's rpaths point at store
paths you actually have.  A prebuilt Nix-store binary could not.

No game data is included -- Hexenwail is an engine and ships no Raven content.
Put a "data1" directory (pak0.pak, pak1.pak) from a GOG, Steam or disc copy of
Hexen II in that folder.  If you don't own it, each zip carries a helper that
downloads the free 1997 three-level demo, verifies it and creates data1:

- Windows: get_demo.cmd, beside hexenwail.exe; double-click it.
- Linux: linux-x86_64/get_demo.sh [folder]; data1 goes into the folder
  given, or the current directory.

The demo data comes from the uHexen2 project and is not ours to relicense.

Compiled gamecode (gamecode/):
This release also carries the Hexen II game logic rebuilt from source, with
fixes that are not in Raven's 1997 progs.dat -- chiefly dropped backpacks
silently vanishing in co-op and deathmatch.  The engine already loads it from
beside the executable on both platforms, so there is nothing to install and
nothing of yours is overwritten.  Launch with -vanillaprogs to ignore it and
use your own install's gamecode instead; the "Gamecode:" line the engine
prints on load always names the file it actually used.

gamecode/ is the same three files kept separately.  On Windows it is the copy
the engine loads, since it sits beside hexenwail.exe; on Linux the engine loads its
own from the platform directory and this is a spare.  Copying it into a Hexen
II folder is needed only to feed a DIFFERENT engine, and that overwrites files
retail keeps loose with no .pak copy to fall back on -- back up first.  Read
gamecode/README.txt; it covers all of this, and lists one deliberate behaviour
change to the Crusader's Glyph of the Ancients.

Crash reporting (Windows):
The Windows build carries Dr. MinGW, so a crash writes "hexenwail.RPT" beside
hexenwail.exe by itself -- nothing to install, nothing to turn on.  Send that file
and qconsole.log with any crash report; between them they name the source file
and line the game died on.

The .exe ships with its debug symbols, which is why those reports are readable.
It costs about 4 MB of download and nothing else: the machine code is identical
to a stripped build and the symbols are never loaded while you play.

Licenses:
- licenses/COPYING.GPL2          Engine (GPL-2.0+)
- licenses/LICENSE.SDL3           SDL3 (Zlib)
- licenses/COPYING.ogg-vorbis    libogg/libvorbis (BSD-3)
- licenses/LICENSE.drmingw       Dr. MinGW crash handler (LGPL-2.1+)
- licenses/LICENSE.libdwarf      libdwarf, via Dr. MinGW (LGPL-2.1+)
- licenses/LICENSE.zlib          zlib, via Dr. MinGW (Zlib)
- dr_mp3, dr_flac, dr_wav are public domain (dr_libs by David Reid)

Built with Nix flakes
EOF

            echo "Release bundle created in $out/release"
          '';

          # AppImage: the release's linux-x86_64 tree in one runnable file
          # (GitHub #173).  Built by hand rather than with appimagetool, which
          # nixpkgs no longer carries: a type-2 AppImage is the AppImage
          # runtime ELF followed by a squashfs of the AppDir, which is all
          # appimagetool does.  The runtime is pinned to a tagged type2-runtime
          # release ("continuous" moves, and would break the hash).
          #
          # The AppDir keeps the FHS layout the binary already relies on:
          # usr/lib through its $ORIGIN rpath, and usr/share/hexenwail for the
          # bundled gamecode (pr_edict.c looks in <exedir>/../share/hexenwail).
          # appimage/AppRun decides the basedir; see the comment there.
          appimage = let
            rel = self.packages.${system}.release;
            runtime = pkgs.fetchurl {
              url = "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64";
              sha256 = "0396xi3km1yd0z4329lbjxmv82ddc40gd0x8hca0ylcj7i28pjig";
            };
          in pkgs.runCommand "hexenwail-appimage-${version}" {
            nativeBuildInputs = [ pkgs.squashfsTools ];
            meta.platforms = [ "x86_64-linux" ];
          } ''
            app=$TMPDIR/AppDir
            mkdir -p $app/usr
            cp -rL ${rel}/release/linux-x86_64/bin $app/usr/
            cp -rL ${rel}/release/linux-x86_64/lib $app/usr/
            cp -rL ${rel}/release/linux-x86_64/share $app/usr/
            chmod -R u+w $app
            install -m755 ${rel}/release/linux-x86_64/get_demo.sh $app/usr/bin/get_demo.sh
            install -m755 ${./appimage/AppRun} $app/AppRun
            sed 's/^Exec=.*/Exec=AppRun/' ${./flatpak/io.github.hexenwail.hexenwail.desktop} \
              > $app/io.github.hexenwail.hexenwail.desktop
            install -m644 ${./engine/resource/hexenwail-256.png} $app/io.github.hexenwail.hexenwail.png
            ln -s io.github.hexenwail.hexenwail.png $app/.DirIcon

            mksquashfs $app $TMPDIR/app.squashfs -root-owned -noappend -comp zstd -quiet
            mkdir -p $out
            cat ${runtime} $TMPDIR/app.squashfs > $out/hexenwail-${version}-x86_64.AppImage
            chmod 755 $out/hexenwail-${version}-x86_64.AppImage
          '';
        };

        # `nix flake check` builds (and install-checks) the engine.  The
        # flake had no `checks` output, so `nix flake check` built nothing
        # (GitHub #481).  The engine package, not `default`: the bundle is
        # a runCommand copy with no install-check hook, and checking it
        # would conflate engine-build and gamecode-copy failures.
        checks = {
          nixos = self.packages.${system}.nixos;

          # The `nix run` launcher loads our own Mesa, on a host with no
          # driver at all (the sandbox) and ahead of a stale host Mesa, and
          # keeps a host NVIDIA driver in front.  No game data and no engine
          # build: it tests glEnv, the file bin/hexenwail sources, with
          # eglinfo/vulkaninfo from the same pin standing in for the engine.
          # The full engine run is scripts/portable-gl-smoke.sh.
          #
          # launcherenv_test is the engine's half: Sys_OpenURL's header,
          # run under this same launcher env, must hand a spawned browser
          # the player's environment back.
          portable-gl = pkgs.runCommandCC "hexenwail-check-portable-gl" {
            nativeBuildInputs = [ pkgs.mesa-demos pkgs.vulkan-tools ];
          } ''
            cp ${./engine/h2shared/sys_launcherenv.h} sys_launcherenv.h
            $CC -std=gnu99 -Wall -Wextra -Werror -I. \
              -o launcherenv_test ${./engine/tests/launcherenv_test.c}
            bash ${./scripts/check-nix-gl-env.sh} ${glEnv} ${pkgs.mesa} \
              $PWD/launcherenv_test > $out || { cat $out; exit 1; }
            cat $out
          '';
        };

        # Development shell for building and testing
        # Rust differential harnesses compile their own C references and
        # archives. Only the core shard builds the engine and needs patched
        # SDL, the shader tools and the rest of the default shell (#832).
        devShells.rust-harness = pkgs.mkShell {
          # sv-main's spawn fixture also compiles the GLQUAKE client arm.
          buildInputs = with pkgs; [ gcc gnumake cmake cargo rustc libGL ];
        };

        devShells.default = pkgs.mkShell {
          # Built from the engine package: inputsFrom pulls in its
          # buildInputs and nativeBuildInputs, so the shell can no longer
          # drift from the package when a dependency is added to one and
          # forgotten in the other.  `nixos`, not `default`: the default is
          # the engine-plus-gamecode bundle.  GitHub #481.
          inputsFrom = [ self.packages.${system}.nixos ];

          buildInputs = with pkgs; [
            gcc
            gnumake

            # Shader toolchain.  Present in the dev shell only, deliberately:
            # nothing in the build consumes it yet, because every shader in the
            # tree is still an inline C string literal and there are zero .glsl
            # files for it to act on (uhexen2-p4ln.4 is what changes that).
            #
            # It is here ahead of that work because without it there is no way
            # to validate a single shader -- the repo's own shader-validator
            # agent shells out to glslangValidator and currently cannot run at
            # all.  glslang compiles GLSL to SPIR-V, which is the form SDL_GPU
            # consumes; spirv-tools supplies the validator and disassembler for
            # inspecting the result; spirv-cross transpiles SPIR-V onward to
            # MSL and HLSL, which is how the Metal and D3D12 backends are fed.
            glslang
            spirv-tools
            spirv-cross
            # shadercross is the flake's own sdl3-shadercross package
            # (#448): the CLI the shaders_cross target runs, SPIR-V ->
            # DXIL/MSL/JSON for the SDL_GPU D3D12 and Metal drivers.  It is
            # the Metal/D3D12 feed now, not the spirv-cross line above.
            self.packages.${system}.sdl3-shadercross
          ];

          shellHook = ''
            echo "Hexenwail development environment"
            echo ""
            echo "Quick commands (see: make help):"
            echo "  make nix-build      - Build Linux with Nix"
            echo "  make nix-release    - Build all platforms (Linux, Win64)"
            echo "  make build          - Build Linux with CMake"
            echo "  make release        - Build all platforms with CMake"
            echo ""
            echo "Direct Nix commands:"
            echo "  nix build .#nixos     - Linux build (NixOS), engine only"
            echo "  nix build .#nixos-bundled  - engine + our gamecode (the default)"
            echo "  nix build .#linux-fhs - Linux build (standard FHS)"
            echo "  nix build .#h2ded     - Dedicated server (headless), engine only"
            echo "  nix build .#h2ded-bundled  - dedicated server + our gamecode"
            echo "  nix build .#utils     - Map/model toolchain (qbsp, light, vis, hcc...)"
            echo "  nix build .#win64     - Windows 64-bit"
            echo "  nix build .#release   - All platforms"
            echo ""
            echo "Direct CMake commands:"
            echo "  cd engine && mkdir -p build && cd build"
            echo "  cmake .. && make"
            echo ""
            echo "Release script:"
            echo "  ./build-release.sh [nix|cmake]"
          '';
        };

        # nix develop .#wasm -- Emscripten plus the Rust toolchain that can
        # build the engine archive for wasm32-unknown-emscripten.  The recipe
        # lives in shell-wasm.nix so `nix-shell shell-wasm.nix` stays a
        # working spelling of the same shell.
        devShells.wasm = import ./shell-wasm.nix {
          inherit pkgs;
          rustToolchain = rustWasm;
        };

        # App for easy running.  nixos-bundled, not nixos: `nix run` should
        # get our gamecode, not silently fall back to the player's retail
        # 1997 progs.dat.  uhexen2-9die.
        apps.default = {
          type = "app";
          program = "${self.packages.${system}.nixos-bundled}/bin/hexenwail";
        };

        # nix run .#get-demo [destination]
        #
        # Fetches Raven's Nov 1997 Hexen II demo data from the uHexen2 project
        # so a fresh checkout has something to run.  This is the imperative
        # route: it installs data1 into a directory you name, off the store,
        # which is what you want beside an unpacked release or a non-Nix
        # build.  packages.demodata is the declarative route to the same
        # bytes; see the redistribution constraint documented there
        # (uhexen2-3vmk).  Neither one puts demo data in an artifact we
        # publish -- both only help the user download it themselves.
        apps.get-demo = {
          type = "app";
          program = "${pkgs.writeShellApplication {
            name = "hexenwail-get-demo";
            runtimeInputs = with pkgs; [ curl gnutar gzip coreutils ];
            text = builtins.readFile ./scripts/get_demo.sh;
          }}/bin/hexenwail-get-demo";
        };
      }
    );
}
