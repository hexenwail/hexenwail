# Flatpak Build

## Updating a release bundle

Hexenwail ships as a [GitHub release bundle](https://github.com/hexenwail/hexenwail/releases/latest),
not through Flathub. `flatpak update` won’t fetch a newer Hexenwail.
If MIDI music is silent, check for an old bundle: versions before
0.7.8-beta.r24 shipped without a soundfont.

Download the new `.flatpak` file and run `flatpak install` followed by
its filename. Include `--user` if you installed the old bundle with `--user`.
You don’t need to build from source or uninstall first.

Very early bundles used a different app ID. If your files are in
`~/.var/app/com.github.bobberb.hexenwail/.hexen2/`, copy that folder to
`~/.var/app/io.github.hexenwail.hexenwail/.hexen2/` before starting the new
app. Don’t overwrite newer saves or settings. Run
`flatpak run io.github.hexenwail.hexenwail` to launch the new copy.

## Requirements

- `flatpak` and `flatpak-builder` installed on your system
- Flathub remote configured

## Build and Install

```bash
# One-time setup
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user flathub org.freedesktop.Platform//25.08 org.freedesktop.Sdk//25.08

# Build and install
flatpak-builder --user --install --force-clean build-dir flatpak/io.github.hexenwail.hexenwail.yml

# Run
flatpak run io.github.hexenwail.hexenwail
```

## Game Data

Copy the **contents** of your retail Hexen II `data1` folder to
`~/.var/app/io.github.hexenwail.hexenwail/.hexen2/data1/`. Keep the loose
files (`PROGS.DAT`, `PROGS2.DAT`, `Hexen.rc`, `Strings.txt`) alongside
`pak0.pak` and `pak1.pak`. The paks alone cannot start a map.
If you converted the archives with `tools/pak2pk3.py`, keep the generated
names (`000-pak0.pk3`, `000-pak1.pk3`) in that same directory.

For Portal of Praevus, copy the entire `portals` folder to
`~/.var/app/io.github.hexenwail.hexenwail/.hexen2/` alongside `data1`.

That is the host side of the sandbox's `--persist=.hexen2`: inside the
sandbox it is `~/.hexen2`, but the app cannot see your real `~/.hexen2`.
With no game data present, the launcher offers to download Raven's free
1997 demo into the same directory.

## Notes

- SDL3 and FluidSynth are built from source as Flatpak modules
- ALSA is disabled (PulseAudio/PipeWire via Flatpak socket)
- A General MIDI soundfont (TimGM6mb, GPL-2) is bundled at
  `/app/share/soundfonts/default.sf2` so MIDI music works out of the box.
  Override it with the `snd_soundfont` cvar or by placing `soundfont.sf2`
  in the game dir.
- Gamepad support via `--device=all` permission (Freedesktop 25.08 dropped `--device=input`)
