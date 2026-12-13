#!/usr/bin/env bash
#
# portable-gl-smoke.sh -- the nix package's engine gets GL on a real GPU: with
# the host's driver, without one, with one it cannot load, and on X11,
# Wayland and Vulkan.
#
# checks.portable-gl proves the launcher environment in the build sandbox
# with eglinfo/vulkaninfo standing in for the engine.  This runs the engine
# itself, on the machine you are sitting at, which the sandbox cannot: it
# needs a display, a GPU and game data.  Run it after touching
# scripts/nix-gl-env.sh or the nixos-bundled launcher.
#
# Each scenario runs the engine for $SECS seconds into `map $MAP`.  "up" is the
# engine still running at the timeout after printing GL_RENDERER or the
# SDL_GPU device (it got a context and kept rendering), AND the launcher's
# "GL driver:" line saying what the scenario expects.  The line matters: on a
# NixOS host whose driver is the same store path as ours, the first four
# would come up with an empty launcher too, and only the line tells them apart.
#
#   session      your session's default video driver
#   x11          SDL_VIDEO_DRIVER=x11 (GLX path, needs Xwayland or X)
#   gpu          -gpu, the SDL_GPU / Vulkan renderer
#   host-gl      HEXENWAIL_HOST_GL=1: the escape hatch uses the system's
#   no-driver    /run/opengl-driver hidden (bwrap): a non-NixOS host
#   broken-host  /run/opengl-driver replaced (bwrap) by one whose Mesa
#                cannot be loaded -- EGL vendor, GLX vendor, Vulkan ICD and
#                device_select layer all point at libraries dlopen rejects.
#                That is the failure the launcher exists for (a host Mesa
#                built on a newer glibc than ours), reproduced on any host.
#   *-control    the bare engine (no launcher) in the no-driver and
#                broken-host sandboxes.  Both must come up DOWN, or the
#                scenarios above proved nothing.
#
# Usage:
#   nix build .#default -o result
#   ./scripts/portable-gl-smoke.sh [basedir]     # basedir: has data1/pak0.pak
#
# Environment: ENGINE (default ./result/bin/hexenwail), MAP (default demo1),
#              SECS (default 12), OUT (log dir, default a mktemp dir)

set -u

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
ENGINE=$(readlink -f "${ENGINE:-$ROOT/result/bin/hexenwail}")
BASEDIR=${1:-$PWD}
MAP=${MAP:-demo1}
SECS=${SECS:-12}
OUT=${OUT:-$(mktemp -d "${TMPDIR:-/tmp}/portable-gl-smoke.XXXXXX")}
BARE=$(dirname "$ENGINE")/../libexec/hexenwail/bin/hexenwail

[ -x "$ENGINE" ] || { echo "portable-gl-smoke: no engine at $ENGINE (set ENGINE=)" >&2; exit 3; }
[ -x "$BARE" ]   || { echo "portable-gl-smoke: $ENGINE is not the nix launcher (no $BARE)" >&2; exit 3; }
[ -f "$BASEDIR/data1/pak0.pak" ] || { echo "portable-gl-smoke: no data1/pak0.pak under $BASEDIR" >&2; exit 3; }
command -v bwrap >/dev/null || { echo "portable-gl-smoke: needs bwrap (bubblewrap)" >&2; exit 3; }

# /run/opengl-driver is a symlink on NixOS; bwrap mounts over its target, or
# over the path itself where nothing is there.
if [ -e /run/opengl-driver ]; then DRV=$(readlink -f /run/opengl-driver); else DRV=/run/opengl-driver; fi

# The broken host: every Mesa entry point a loader could reach names an empty
# file, which dlopen rejects ("file too short") just as it rejects a library
# needing a newer glibc.
FAKE=$OUT/broken-host
mkdir -p "$FAKE/lib" "$FAKE/share/glvnd/egl_vendor.d" "$FAKE/share/vulkan/icd.d" "$FAKE/share/vulkan/implicit_layer.d"
for lib in libEGL_mesa.so.0 libGLX_mesa.so.0 libvulkan_intel.so libvulkan_radeon.so libVkLayer_MESA_device_select.so; do
	: > "$FAKE/lib/$lib"
done
printf '{"file_format_version":"1.0.0","ICD":{"library_path":"%s/libEGL_mesa.so.0"}}\n' "$DRV/lib" \
	> "$FAKE/share/glvnd/egl_vendor.d/50_mesa.json"
for icd in intel radeon; do
	printf '{"file_format_version":"1.0.1","ICD":{"library_path":"%s/libvulkan_%s.so","api_version":"1.4.0"}}\n' "$DRV/lib" "$icd" \
		> "$FAKE/share/vulkan/icd.d/${icd}_icd.x86_64.json"
done
printf '{"file_format_version":"1.0.0","layer":{"name":"VK_LAYER_MESA_device_select","type":"GLOBAL","library_path":"%s/libVkLayer_MESA_device_select.so","api_version":"1.4.0","implementation_version":"1","description":"broken","disable_environment":{"NODEVICE_SELECT":"1"}}}\n' "$DRV/lib" \
	> "$FAKE/share/vulkan/implicit_layer.d/VkLayer_MESA_device_select.json"

# timeout runs INSIDE bwrap (see run): killing bwrap from outside leaves the
# engine running with its stdout unflushed, and the log reads as a failure.
NO_DRIVER=(bwrap --dev-bind / / --die-with-parent --tmpfs "$DRV")
BROKEN=(bwrap --dev-bind / / --die-with-parent --bind "$FAKE" "$DRV")

fails=0
# run <name> <expect up|down> <launcher line pattern, or -> <command...>
# PRE=(...) goes in front of the timeout, for a sandbox it must run inside.
PRE=()
run () {
	local name=$1 expect=$2 line=$3 rc got why=; shift 3
	(cd "$BASEDIR" && "${PRE[@]}" timeout -k 5 "$SECS" "$@" -basedir "$BASEDIR" +map "$MAP") >"$OUT/$name.log" 2>&1
	rc=$?
	if [ "$rc" -eq 124 ] && grep -qE "GL_RENDERER:|SDL_GPU: vulkan on" "$OUT/$name.log"; then got=up; else got=down; fi
	if [ "$line" != - ] && ! grep -qE "^hexenwail: GL driver: $line" "$OUT/$name.log"; then
		why=" but the launcher did not say 'GL driver: $line'"
	fi
	if [ "$got" = "$expect" ] && [ -z "$why" ]; then
		echo "ok   - $name: $got"
	else
		echo "FAIL - $name: $got (rc $rc), want $expect$why"; fails=$((fails + 1))
	fi
	grep -hE "^hexenwail: GL driver:|SDL video driver:|GL_RENDERER:|SDL_GPU: vulkan on|FATAL|Loader Message" "$OUT/$name.log" | sed 's/^/       /' | head -5
}

echo "portable-gl-smoke: $ENGINE, data $BASEDIR, logs $OUT"
run session  up "bundled Mesa" "$ENGINE"
run x11      up "bundled Mesa" env SDL_VIDEO_DRIVER=x11 "$ENGINE"
run gpu      up "bundled Mesa" "$ENGINE" -gpu
run host-gl  up "the system's \(HEXENWAIL_HOST_GL" env HEXENWAIL_HOST_GL=1 "$ENGINE"
PRE=("${NO_DRIVER[@]}")
run no-driver         up   "bundled Mesa" "$ENGINE"
run no-driver-control down -              "$BARE"
PRE=("${BROKEN[@]}")
run broken-host       up   "bundled Mesa" "$ENGINE"
run broken-host-x11   up   "bundled Mesa" env SDL_VIDEO_DRIVER=x11 "$ENGINE"
run broken-host-gpu   up   "bundled Mesa" "$ENGINE" -gpu
run broken-host-control down -            "$BARE"
PRE=()

echo
if [ "$fails" -eq 0 ]; then echo "portable-gl-smoke: all passed"; exit 0; fi
echo "portable-gl-smoke: $fails failed (logs in $OUT)"
exit 1
