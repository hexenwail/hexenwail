#!/usr/bin/env python3
"""Check FFmpeg music through the native client's mixer and SDL disk output.

  nix shell --inputs-from . nixpkgs#ffmpeg-headless -c python3 tools/test_ffmpeg_music.py ENGINE BASEDIR

Use the ffmpeg-music client and a tools/mk-synth-testgame.py basedir. Set
__EGL_VENDOR_LIBRARY_FILENAMES as in gl-synth-smoke.sh for headless Mesa.
With --retail, pass a registered install instead: this also exercises a
DEFLATED .pk3, which -testdata deliberately disallows. All writes go to a
throwaway profile, never the supplied game directory.
"""
import argparse
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


RATE = 44100
# Distinct whole numbers of cycles per 20 ms analysis window.
TONES = {"m4a": ("aac", 450), "aac": ("aac", 750),
         "ac3": ("ac3", 1150), "wma": ("wmav2", 1650)}


def prepare(data, retail):
    music = data / "music"
    music.mkdir(parents=True)
    # Supply our own startup script so no map, menu music, or local autoexec
    # interferes. Wait past startup before setting the early-locked volumes.
    script = ["music_stop", "host_maxfps 30", "wait\n" * 6,
              "volume 0", "bgmvolume 1", "music_loop 1"]
    for ext, (codec, hz) in TONES.items():
        track = music / f"fftest_{ext}.{ext}"
        # Mono, stereo and a 5.1 input that needs downmixing.
        channels = {"aac": 1, "ac3": 6}.get(ext, 2)
        subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-f", "lavfi",
                        "-i", f"sine=frequency={hz}:sample_rate={RATE}:duration=0.25",
                        "-ac", str(channels), "-c:a", codec, "-b:a", "192k", track],
                       check=True, timeout=15)
        if retail and ext == "m4a":
            with zipfile.ZipFile(data / "fftest.pk3", "w", zipfile.ZIP_DEFLATED) as pk3:
                pk3.write(track, f"music/{track.name}")
            track.unlink()  # loose files would shadow the archive

        # Exercise extensionless lookup as well as explicit file names.
        name = track.stem if ext == "wma" else track.name
        script.extend([f"music {name}", "wait\n" * 30])
        if ext == "m4a":
            # A failed open must not prevent the next track from starting.
            (music / "broken.m4a").write_bytes(b"not an MPEG-4 audio container")
            script.extend(["music broken.m4a", "wait\n" * 6])
    script.extend(["music_stop", "echo FFMPEG-MUSIC-DONE", "quit"])
    (data / "hexen.rc").write_text("\n".join(script) + "\n")


def audible_ms(recording):
    # SDL3's disk device writes native signed 16-bit stereo at the requested
    # 44100 Hz. Analyse one channel without assuming a startup delay or FPS.
    left = memoryview(recording).cast("h")[::2]
    size = RATE // 50
    heard = dict.fromkeys(TONES, 0)
    coeff = {ext: 2 * math.cos(math.tau * hz / RATE) for ext, (_, hz) in TONES.items()}
    for start in range(0, len(left) - size + 1, size):
        window = left[start:start + size]
        energy = sum(x * x for x in window)
        if energy < size * 256**2:
            continue
        # Goertzel: only count loud windows with >70% of their energy in
        # the expected frequency, not arbitrary sound or decoder noise.
        for ext, c in coeff.items():
            a = b = 0.0
            for x in window:
                a, b = x + c * a - b, a
            if 2 * (a*a + b*b - c*a*b) > 0.70 * size * energy:
                heard[ext] += 20
                break
    return heard


def run(args, profile):
    prepare(profile / "data1", args.retail)
    audio = profile / "audio.raw"
    env = dict(os.environ, HOME=str(profile), XDG_DATA_HOME=str(profile),
               LIBGL_ALWAYS_SOFTWARE="1", SDL_VIDEODRIVER="offscreen",
               SDL_VIDEO_DRIVER="offscreen", SDL_AUDIODRIVER="disk", SDL_AUDIO_DRIVER="disk",
               SDL_AUDIO_DISK_OUTPUT_FILE=str(audio), SDL_AUDIO_DISK_TIMESCALE="1")
    env.pop("LD_LIBRARY_PATH", None)
    cmd = [args.engine.resolve(), "-basedir", args.basedir.resolve(), "-userdir", profile,
           "-window", "-width", "640", "-height", "480", "-nomidi", "-nocdaudio",
           "-noportals", "-nolan", "-nojoy", "-nomouse",
           "-sndsdl", "-sndspeed", str(RATE), "-sndchannels", "2", "-condebug"]
    if not args.retail:
        cmd.append("-testdata")
    try:
        result = subprocess.run(cmd, cwd=profile, env=env, stdin=subprocess.DEVNULL, timeout=90)
        log = (profile / "qconsole.log").read_text(errors="replace")
        if result.returncode or "FFMPEG-MUSIC-DONE" not in log:
            sys.exit(f"FAIL: client did not finish cleanly (exit {result.returncode})")
        if "Couldn't handle music file broken.m4a" not in log:
            sys.exit("FAIL: missing rejection of malformed M4A")
        if not audio.is_file():
            sys.exit("FAIL: SDL disk driver produced no recording")
        heard = audible_ms(audio.read_bytes())
        # Each clip is just 250 ms. Hearing at least 500 ms requires a
        # successful rewind, with margin for lossy padding and scheduling.
        if min(heard.values()) < 500:
            sys.exit(f"FAIL: expected at least 500 ms per tone, heard (ms): {heard}")
    finally:
        log_file = profile / "qconsole.log"
        if sys.exc_info()[0] and log_file.is_file():
            print(log_file.read_text(errors="replace"), file=sys.stderr)
    print(f"PASS: rejected malformed M4A; looped tones (ms): {heard}"
          + (" (M4A in deflated PK3)" if args.retail else ""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("engine", type=Path)
    parser.add_argument("basedir", type=Path)
    parser.add_argument("--retail", action="store_true", help="use registered data and a deflated PK3")
    args = parser.parse_args()
    if not args.retail and not (args.basedir / "data1/hexenwail-testdata.txt").is_file():
        parser.error("expected a mk-synth-testgame.py basedir (or --retail for registered data)")
    with tempfile.TemporaryDirectory(prefix="ffmpeg-music.") as tmp:
        run(args, Path(tmp))
