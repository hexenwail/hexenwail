#!/usr/bin/env bash
# Linux desktop, GL and SDL_GPU Vulkan. Same inputs as gpu-replay.py:
#   bash tools/gpu-time/build.sh /tmp/timers
#   nix develop -c python3 tools/gpu-replay.py trace before after --suite profile --timers /tmp/timers
#
# CSV rows are keyed by engine host_frame, not query retirement order.
# wall_ns = elapsed host time, cpu_ns = calling thread CPU, device_ns =
# timestamp delta (blank on host-only rows). 'driver' covers selected calls,
# not all driver work. 'wait' times existing explicit waits, not implicit
# stalls. API rows can be nested within passes; don't sum these columns.
# GL batch = r_speeds 2 view. World excludes shadow. Dispatch rows are
# nested in the view; post_dispatch runs after it and before swap. The
# latter is read only if ready at ring reuse. Dropped = skipped samples;
# unretired = tail still outstanding at exit. Never drain for the trace.
# Vulkan batch = command buffer recording, pass = zero-based render pass
# or compute dispatch within it; x/y[/z] = render extent or group counts.
# Top-to-bottom intervals may overlap or include queue bubbles. Neither
# backend measures pure shader occupancy. Use uninstrumented runs for FPS.
set -euo pipefail
out=${1:?usage: bash tools/gpu-time/build.sh OUTPUT_DIRECTORY}
mkdir -p "$out"
out=$(realpath "$out")
cd "$(dirname "$0")"
gl=$(nix build --no-link --print-out-paths nixpkgs#libglvnd.dev)
vk=$(nix build --no-link --print-out-paths nixpkgs#vulkan-headers)
loader=$(nix build --no-link --print-out-paths nixpkgs#vulkan-loader)
cc=(nix shell nixpkgs#gcc --command cc -O2 -fPIC -shared -Wall -Wextra -Wl,-z,defs)
"${cc[@]}" -I"$gl/include" gl.c -ldl -o "$out/gl-time.so"
"${cc[@]}" -I"$vk/include" vk.c -L"$loader/lib" -Wl,-rpath,"$loader/lib" -lvulkan -ldl -o "$out/vk-time.so"
