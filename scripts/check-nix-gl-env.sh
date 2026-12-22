#!/usr/bin/env bash
#
# check-nix-gl-env.sh -- tests for scripts/nix-gl-env.sh, the launcher
# environment that makes the nix package load its own Mesa.
#
# Run by checks.portable-gl (`nix flake check`, or
# `nix build .#checks.x86_64-linux.portable-gl`), inside the nix build sandbox.
# The sandbox is the point: it has no /run/opengl-driver and no GPU, which is
# exactly a non-NixOS host, so "eglinfo finds a GL driver here" proves the
# package carries its own and needs nothing from the machine.
#
# The negative controls are what make the positive ones mean something: the
# same eglinfo / vulkaninfo, WITHOUT the environment, must find no driver.
# If they ever do, the sandbox leaked a host driver and the test would pass on
# a broken launcher, so it fails instead.
#
# Usage: check-nix-gl-env.sh <gl-env.sh> <mesa store path> [launcherenv_test]
#   needs eglinfo (mesa-demos) and vulkaninfo (vulkan-tools) on PATH.
#   launcherenv_test (engine/tests/launcherenv_test.c, built against the
#   engine's sys_launcherenv.h) runs under this very gl-env.sh to prove the
#   engine hands a spawned browser the player's environment back.

set -u

GL_ENV=$1
MESA=$2
LAUNCHERENV_TEST=${3:-}
fails=0
pass () { echo "ok   - $*"; }
fail () { echo "FAIL - $*"; fails=$((fails + 1)); }
# expect_eq <got> <want> <what>
expect_eq () {
	if [ "$1" = "$2" ]; then pass "$3"; else fail "$3: got '$1', want '$2'"; fi
}
# expect_report <pattern> <what>: the launcher's stderr line from the last probe
expect_report () {
	if grep -q -- "$1" "$WORK/last.stderr"; then pass "$2"
	else fail "$2: launcher said '$(cat "$WORK/last.stderr")'"; fi
}

# Run the env script in a clean subshell with the given extra environment
# and print one variable (or <unset>) after it has run.  stderr (the
# launcher's one-line report) goes to $WORK/last.stderr for the assertions.
# The single quotes are the point: $1/$2 expand in the inner sh, not here.
WORK=$(mktemp -d)
probe () {
	local var=$1; shift
	# shellcheck disable=SC2016
	env -i PATH="$PATH" "$@" sh -c '. "$1"; eval "printf %s \"\${$2-<unset>}\""' \
		_ "$GL_ENV" "$var" 2>"$WORK/last.stderr"
}

# --- a fake host -------------------------------------------------------------
# A NixOS host with an NVIDIA driver next to its (stale) Mesa.  Only the file
# NAMES matter to the launcher; the library paths inside are never opened here.
HOST=$WORK/host
mkdir -p "$HOST/share/glvnd/egl_vendor.d" "$HOST/share/vulkan/icd.d"
echo '{"ICD":{"library_path":"/nonexistent/libEGL_mesa.so.0"}}' \
	> "$HOST/share/glvnd/egl_vendor.d/50_mesa.json"
echo '{"ICD":{"library_path":"/nonexistent/libEGL_nvidia.so.0"}}' \
	> "$HOST/share/glvnd/egl_vendor.d/10_nvidia.json"
echo '{"ICD":{"library_path":"/nonexistent/libvulkan_intel.so"}}' \
	> "$HOST/share/vulkan/icd.d/intel_icd.x86_64.json"
echo '{"ICD":{"library_path":"/nonexistent/libGLX_nvidia.so.0"}}' \
	> "$HOST/share/vulkan/icd.d/nvidia_icd.x86_64.json"
# A host Mesa NEWER than ours, shipping a vendor file our Mesa has no copy of:
# recognised by what it loads, not by its name.
echo '{"ICD":{"library_path":"/nix/store/xxx-mesa-99.0/lib/libEGL_mesa.so.0"}}' \
	> "$HOST/share/glvnd/egl_vendor.d/60_mesa_next.json"
echo '{"ICD":{"library_path":"/nix/store/xxx-mesa-99.0/lib/libvulkan_newgpu.so"}}' \
	> "$HOST/share/vulkan/icd.d/newgpu_icd.x86_64.json"
NOHOST=$WORK/no-host          # never created: a host with no driver at all

OUR_EGL=$MESA/share/glvnd/egl_vendor.d/50_mesa.json

# --- 1. no host driver: ours alone ------------------------------------------
v=$(probe __EGL_VENDOR_LIBRARY_FILENAMES HEXENWAIL_HOST_DRIVER_DIR="$NOHOST")
expect_eq "$v" "$OUR_EGL" "no host driver: EGL vendors are ours alone"
expect_report '^hexenwail: Using bundled Mesa [0-9][^ ]*$' "launcher reports the bundled Mesa version on stderr"

v=$(probe VK_DRIVER_FILES HEXENWAIL_HOST_DRIVER_DIR="$NOHOST")
want=$(printf '%s:' "$MESA"/share/vulkan/icd.d/*.json); want=${want%:}
expect_eq "$v" "$want" "no host driver: Vulkan ICDs are ours alone"

v=$(probe LD_LIBRARY_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST")
expect_eq "$v" "$MESA/lib" "LD_LIBRARY_PATH is our Mesa (GLX vendor lookup)"
v=$(probe LD_LIBRARY_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" LD_LIBRARY_PATH=/keep/me)
expect_eq "$v" "$MESA/lib:/keep/me" "a caller's LD_LIBRARY_PATH is kept, after ours"

# --- 2. NixOS host with NVIDIA + stale Mesa ----------------------------------
v=$(probe __EGL_VENDOR_LIBRARY_FILENAMES HEXENWAIL_HOST_DRIVER_DIR="$HOST")
expect_eq "$v" "$HOST/share/glvnd/egl_vendor.d/10_nvidia.json:$OUR_EGL" \
	"NVIDIA host: its EGL vendor first, host Mesa dropped, ours last"
expect_report ' (host drivers first)$' 'launcher reports host driver precedence'

v=$(probe VK_DRIVER_FILES HEXENWAIL_HOST_DRIVER_DIR="$HOST")
case $v in
	"$HOST/share/vulkan/icd.d/nvidia_icd.x86_64.json:$MESA/"*) pass "NVIDIA host: its Vulkan ICD first, then ours" ;;
	*) fail "NVIDIA host: VK_DRIVER_FILES = '$v'" ;;
esac
case :$v: in
	*":$HOST/share/vulkan/icd.d/intel_icd.x86_64.json:"*) fail "host Mesa Vulkan ICD leaked into VK_DRIVER_FILES" ;;
	*) pass "host Mesa Vulkan ICD is not used" ;;
esac
v2=$(probe VK_ICD_FILENAMES HEXENWAIL_HOST_DRIVER_DIR="$HOST")
expect_eq "$v2" "$v" "VK_ICD_FILENAMES mirrors VK_DRIVER_FILES (older loaders)"

v=$(probe VK_ADD_IMPLICIT_LAYER_PATH HEXENWAIL_HOST_DRIVER_DIR="$HOST")
expect_eq "$v" "$MESA/share/vulkan/implicit_layer.d" \
	"our implicit layers come first (the host's device_select is dropped as a duplicate)"
case :$(probe VK_DRIVER_FILES HEXENWAIL_HOST_DRIVER_DIR="$HOST"): in
	*newgpu*) fail "a newer host Mesa's ICD, under a name ours lacks, was kept" ;;
	*) pass "a newer host Mesa's ICD, under a name ours lacks, is still recognised as Mesa" ;;
esac

# --- the record Sys_OpenURL undoes for child processes -----------------------
v=$(probe HEXENWAIL_LAUNCHER_ENV HEXENWAIL_HOST_DRIVER_DIR="$NOHOST")
expect_eq "$v" "__EGL_VENDOR_LIBRARY_FILENAMES LD_LIBRARY_PATH GBM_BACKENDS_PATH VK_DRIVER_FILES VK_ICD_FILENAMES VK_ADD_IMPLICIT_LAYER_PATH" \
	"HEXENWAIL_LAUNCHER_ENV names every variable the launcher set"
v=$(probe HEXENWAIL_ORIG_LD_LIBRARY_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" LD_LIBRARY_PATH=/keep/me)
expect_eq "$v" "/keep/me" "a variable the player had is saved in HEXENWAIL_ORIG_<name>"
v=$(probe HEXENWAIL_ORIG_GBM_BACKENDS_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST")
expect_eq "$v" "<unset>" "a variable the player never had gets no HEXENWAIL_ORIG_<name>"
v=$(probe HEXENWAIL_ORIG_LD_LIBRARY_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" LD_LIBRARY_PATH=)
expect_eq "$v" "" "set-but-empty is saved as empty, not as unset"
# A caller-chosen GBM backend is an escape hatch of its own: kept as-is, and
# not recorded as launcher-set (a child inherits the caller's value anyway).
v=$(probe GBM_BACKENDS_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" GBM_BACKENDS_PATH=/keep/gbm)
expect_eq "$v" "/keep/gbm" "a caller's GBM_BACKENDS_PATH is kept, not overwritten"
v=$(probe HEXENWAIL_LAUNCHER_ENV HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" GBM_BACKENDS_PATH=/keep/gbm)
expect_eq "$v" "__EGL_VENDOR_LIBRARY_FILENAMES LD_LIBRARY_PATH VK_DRIVER_FILES VK_ICD_FILENAMES VK_ADD_IMPLICIT_LAYER_PATH" \
	"a kept GBM_BACKENDS_PATH is not named in HEXENWAIL_LAUNCHER_ENV"
v=$(probe HEXENWAIL_ORIG_GBM_BACKENDS_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" GBM_BACKENDS_PATH=/keep/gbm)
expect_eq "$v" "<unset>" "a kept GBM_BACKENDS_PATH gets no HEXENWAIL_ORIG_<name>"
v=$(probe GBM_BACKENDS_PATH HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" GBM_BACKENDS_PATH=)
expect_eq "$v" "" "set-but-empty GBM_BACKENDS_PATH is kept empty, not filled in"

# --- 3. the escape hatches, per API --------------------------------------------
# HEXENWAIL_HOST_GL=1: nothing at all is changed.
e=$(probe __EGL_VENDOR_LIBRARY_FILENAMES HEXENWAIL_HOST_DRIVER_DIR="$HOST" HEXENWAIL_HOST_GL=1)
l=$(probe HEXENWAIL_LAUNCHER_ENV HEXENWAIL_HOST_DRIVER_DIR="$HOST" HEXENWAIL_HOST_GL=1)
if [ "$e" = "<unset>" ] && [ "$l" = "<unset>" ] && grep -q "Using system drivers (HEXENWAIL_HOST_GL" "$WORK/last.stderr"; then
	pass "HEXENWAIL_HOST_GL=1: the system's driver, environment untouched"
else
	fail "HEXENWAIL_HOST_GL=1: EGL='$e' LAUNCHER_ENV='$l' stderr=$(cat "$WORK/last.stderr")"
fi
# nixGLNvidia / a caller's EGL choice: GL left alone, Vulkan still ours.
for case_ in "__EGL_VENDOR_LIBRARY_FILENAMES=/x.json" "__EGL_VENDOR_LIBRARY_DIRS=/x"; do
	e=$(probe __EGL_VENDOR_LIBRARY_FILENAMES HEXENWAIL_HOST_DRIVER_DIR="$HOST" "$case_")
	l=$(probe LD_LIBRARY_PATH HEXENWAIL_HOST_DRIVER_DIR="$HOST" "$case_")
	k=$(probe VK_DRIVER_FILES HEXENWAIL_HOST_DRIVER_DIR="$HOST" "$case_")
	case $case_ in __EGL_VENDOR_LIBRARY_FILENAMES=*) want_e=${case_#*=} ;; *) want_e="<unset>" ;; esac
	if [ "$e" = "$want_e" ] && [ "$l" = "<unset>" ] && [ "$k" != "<unset>" ] \
		&& grep -q "system GL, bundled Mesa" "$WORK/last.stderr"; then
		pass "$case_: GL left to the caller, Vulkan still ours"
	else
		fail "$case_: EGL='$e' LD_LIBRARY_PATH='$l' VK_DRIVER_FILES='$k' stderr=$(cat "$WORK/last.stderr")"
	fi
done
# nixVulkanIntel / a caller's Vulkan choice: Vulkan left alone, GL still ours.
# (The first launcher stood aside for both here, so `nixVulkanIntel
# hexenwail` got no GL at all on a non-NixOS host.)
for case_ in "VK_ICD_FILENAMES=/x.json" "VK_DRIVER_FILES=/x.json"; do
	e=$(probe __EGL_VENDOR_LIBRARY_FILENAMES HEXENWAIL_HOST_DRIVER_DIR="$HOST" "$case_")
	k=$(probe "${case_%%=*}" HEXENWAIL_HOST_DRIVER_DIR="$HOST" "$case_")
	a=$(probe VK_ADD_IMPLICIT_LAYER_PATH HEXENWAIL_HOST_DRIVER_DIR="$HOST" "$case_")
	case $e in *"$OUR_EGL") eok=1 ;; *) eok= ;; esac
	if [ -n "$eok" ] && [ "$k" = "${case_#*=}" ] && [ "$a" = "<unset>" ] \
		&& grep -q "bundled Mesa .* for GL, system Vulkan" "$WORK/last.stderr"; then
		pass "$case_: Vulkan left to the caller, GL still ours"
	else
		fail "$case_: EGL='$e' ${case_%%=*}='$k' VK_ADD_IMPLICIT_LAYER_PATH='$a' stderr=$(cat "$WORK/last.stderr")"
	fi
done
v=$(probe VK_DRIVER_FILES HEXENWAIL_HOST_DRIVER_DIR="$HOST" HEXENWAIL_HOST_GL=0)
if [ "$v" != "<unset>" ]; then pass "HEXENWAIL_HOST_GL=0 means off, not on"
else fail "HEXENWAIL_HOST_GL=0 switched to the host driver"; fi

# --- 4. no helper names leak into the engine's environment -------------------
# shellcheck disable=SC2016
leak=$(env -i PATH="$PATH" HEXENWAIL_HOST_DRIVER_DIR="$HOST" sh -c '. "$1"; set | grep "^_hw_"; command -v _hw_host_only _hw_set _hw_ours' _ "$GL_ENV" 2>/dev/null)
expect_eq "$leak" "" "no _hw_ variables or functions left behind"

# --- 5. the real thing: a driver loads with nothing from the host ------------
# Software rendering because the sandbox has no GPU; the loader path that
# finds the vendor and dlopens our libEGL_mesa / libvulkan_lvp is the same one
# that finds iris or radeonsi on a real machine.
export LIBGL_ALWAYS_SOFTWARE=1 HOME=$WORK
if env -i PATH="$PATH" HOME="$HOME" eglinfo -B -p surfaceless >"$WORK/egl-bare.log" 2>&1 \
	&& grep -q "OpenGL core profile renderer" "$WORK/egl-bare.log"; then
	fail "negative control: eglinfo found a GL driver WITHOUT the launcher env (sandbox leaked a host driver?)"
else
	pass "negative control: without the launcher env there is no GL driver"
fi
# shellcheck disable=SC2016  # $1 is the inner sh's, on purpose
if env -i PATH="$PATH" HOME="$HOME" LIBGL_ALWAYS_SOFTWARE=1 HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" \
	sh -c '. "$1" 2>/dev/null; exec eglinfo -B -p surfaceless' _ "$GL_ENV" >"$WORK/egl.log" 2>&1 \
	&& grep -q "OpenGL core profile renderer" "$WORK/egl.log"; then
	pass "with the launcher env, EGL opens our Mesa: $(grep -m1 'OpenGL core profile renderer' "$WORK/egl.log" | sed 's/^ *//')"
	ver=$(grep -m1 "OpenGL core profile version" "$WORK/egl.log" | sed 's/.*version: *//')
	case $ver in
		4.[3-9]*) pass "core profile $ver meets the engine's GL 4.3" ;;
		*) fail "core profile '$ver' is below the engine's GL 4.3" ;;
	esac
else
	fail "with the launcher env, eglinfo found no GL driver:"; sed 's/^/     /' "$WORK/egl.log" | head -30
fi

if env -i PATH="$PATH" HOME="$HOME" vulkaninfo --summary >"$WORK/vk-bare.log" 2>&1 \
	&& grep -q "deviceName" "$WORK/vk-bare.log"; then
	fail "negative control: vulkaninfo found a device WITHOUT the launcher env"
else
	pass "negative control: without the launcher env there is no Vulkan device"
fi
# shellcheck disable=SC2016  # $1 is the inner sh's, on purpose
if env -i PATH="$PATH" HOME="$HOME" HEXENWAIL_HOST_DRIVER_DIR="$NOHOST" \
	sh -c '. "$1" 2>/dev/null; exec vulkaninfo --summary' _ "$GL_ENV" >"$WORK/vk.log" 2>&1 \
	&& grep -q "deviceName" "$WORK/vk.log"; then
	pass "with the launcher env, Vulkan (the -gpu path) finds: $(grep -m1 deviceName "$WORK/vk.log" | sed 's/^ *//')"
else
	fail "with the launcher env, vulkaninfo found no device:"; sed 's/^/     /' "$WORK/vk.log" | head -30
fi

# --- 6. the engine's side: a spawned browser gets the player's environment ---
if [ -n "$LAUNCHERENV_TEST" ]; then
	if "$LAUNCHERENV_TEST" >"$WORK/le-unit.log" 2>&1; then
		pass "launcherenv_test (unit): $(grep -c '^ok' "$WORK/le-unit.log") assertions"
	else
		fail "launcherenv_test (unit):"; sed 's/^/     /' "$WORK/le-unit.log"
	fi
	# Under the real launcher, a player with LD_LIBRARY_PATH=/keep/me and no
	# GL variables: the child must see exactly that.
	# shellcheck disable=SC2016  # $1/$2 are the inner sh's, on purpose
	if env -i PATH="$PATH" HEXENWAIL_HOST_DRIVER_DIR="$HOST" LD_LIBRARY_PATH=/keep/me \
		sh -c '. "$1" 2>/dev/null; exec "$2" --expect LD_LIBRARY_PATH=/keep/me \
			__EGL_VENDOR_LIBRARY_FILENAMES= VK_DRIVER_FILES= VK_ICD_FILENAMES= \
			GBM_BACKENDS_PATH= VK_ADD_IMPLICIT_LAYER_PATH=' _ "$GL_ENV" "$LAUNCHERENV_TEST" \
		>"$WORK/le-int.log" 2>&1; then
		pass "launcherenv_test under the real launcher: $(grep -c '^ok' "$WORK/le-int.log") assertions"
	else
		fail "launcherenv_test under the real launcher:"; sed 's/^/     /' "$WORK/le-int.log"
	fi
else
	echo "skip - launcherenv_test not given"
fi

echo
if [ "$fails" -eq 0 ]; then
	echo "check-nix-gl-env: all passed"
	exit 0
fi
echo "check-nix-gl-env: $fails failed (work dir $WORK)"
exit 1
