# libsndfile and soundfonts

[Issue #168](https://github.com/hexenwail/hexenwail/issues/168) tracked five findings
from the August 2026 closure scan. The original route was FluidSynth calling
`sf_open_virtual` on SF3 sample data, with automatic format detection. As of
2026-12-18 **the packaged clients do not use libsndfile to load soundfonts**.
A locally built client linked against a distribution's FluidSynth can differ.

## What ships

| Client | Soundfont path | Evidence |
|---|---|---|
| Windows | Windows MIDI (`midiStream`), no FluidSynth | The 0.8.1.8 client imports `midiStreamOpen` and `midiStreamOut` from `WINMM.dll`. Neither the EXE nor any of the 12 DLLs imports FluidSynth or libsndfile. |
| Linux ZIP and AppImage | FluidSynth, SF3 via libvorbisfile | In the 0.8.1.8 ZIP, `libfluidsynth.so.3` needs `libvorbisfile.so.3`; neither the client nor any bundled library needs libsndfile. The AppImage uses the same `linux-fhs` bundle, whose build rejects a bundled `libsndfile.so*`. |
| NixOS and default dev shell | `fluidsynthPortable`, as in the ZIP | `libfluidsynth.so.3` needs `libvorbisfile.so.3`, not libsndfile. The derivation forbids all libsndfile outputs via `disallowedRequisites`. The shell inherits the client's dependencies. |
| Flatpak | Its own FluidSynth build with the same SF3 patch | The manifest disables libsndfile. Its post-install check requires libvorbisfile and rejects libsndfile on FluidSynth. `tools/test_flatpak_sf3.py` checks the recipe. |

For the [0.8.1.8 release](https://github.com/hexenwail/hexenwail/releases/tag/0.8.1.8),
verify both ZIPs against `SHA256SUMS` and unpack separately. From the Windows
folder use `objdump -p *.exe *.dll` (DLL names and imported functions); from the
Linux folder use `readelf -d linux-x86_64/bin/hexenwail linux-x86_64/lib/*.so*`
(`NEEDED`). These are dependency checks, not a native Windows playback test.

`snd_soundfont` still accepts a path and can reload a font mid-session. The
change is the decoder: `patches/fluidsynth-sf3-vorbisfile.patch` opens only
Ogg Vorbis for compressed samples. The NixOS runtime closure can still contain
libsndfile through SDL3 → PulseAudio → libpulsecommon. That dependency is for
PulseAudio's sample-file API, not the engine's soundfont loader. The weekly
vulnix scan still reports libsndfile; it is **not** whitelisted.

## Package status, 2026-12-18

Recorded pinned libsndfile version: 1.2.2

Recorded pinned backports: CVE-2024-50612 CVE-2026-37555

Both the [native pin](https://github.com/NixOS/nixpkgs/blob/78cc855faf4382e44b781c23bf9f456b924ef0e2/pkgs/by-name/li/libsndfile/package.nix)
and the [portable pin](https://github.com/NixOS/nixpkgs/blob/5d67bbb77f884d1241d78cc7037efa20762c5294/pkgs/by-name/li/libsndfile/package.nix)
include two backports missing from the August pin. The version alone did not change.

| Finding | Code in libsndfile | Patch evidence in both recipes |
|---|---|---|
| CVE-2024-50612 | Vorbis `vorbis_analysis_wrote` | `4755f5b` |
| CVE-2026-37555 | IMA ADPCM | Both `9a82911` (AIFF) and `cdadf9a` (WAV and close paths) |
| CVE-2025-52194 | IRCAM header reader | No marker for the [upstream samplerate conversion fix](https://github.com/libsndfile/libsndfile/pull/1147). This is a different format from SF3's Vorbis samples. |
| CVE-2024-50613 | MP3 encoder close | No marker. Soundfont playback does not encode MP3. |
| CVE-2025-56226 | MP3 encoder initialisation | No marker. Same distinction as above. |

Run `scripts/check-libsndfile-pin.sh` after changing either flake input. It
compares the two locked recipes with the records above and reports unstable
HEAD separately. A missing marker is not proof of vulnerability: inspect any
new patch sources and the release notes before changing the records. A new
version or different backports warrant review even if the loader is unchanged.

The separate policy decision for #168 is whether to keep reporting the
closure-only findings. Do not infer a package fix from lack of exposure in
Hexenwail, or whitelist a library solely because these five paths are absent.
