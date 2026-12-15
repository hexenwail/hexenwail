# shellcheck shell=sh
#
# nix-gl-env.sh -- point the EGL, GLX, GBM and Vulkan loaders at the Mesa this
# package was built with, so the engine never loads the host's Mesa.
#
# Sourced by the nix package's bin/hexenwail (packages.nixos-bundled, which is
# packages.default and what `nix run` starts) before it execs the engine.  Not
# used by linux-fhs, the AppImage or the release zip: those link the host's
# own libraries and are meant to load its driver.  POSIX sh: tested under
# dash, busybox sh and bash, with and without set -u.
#
# WHY.  A nix-built engine carries the glibc of the nixpkgs the flake pins.  A
# GL driver is a set of shared libraries loaded INTO the engine process, so it
# has to run on that glibc too.  On NixOS the driver comes from
# /run/opengl-driver, built from the host's nixpkgs, and the host moves on
# while a release tag's pin does not.  Once the host's Mesa needs a newer
# glibc than the engine has, the loader refuses it:
#
#   glibc-2.42/lib/libm.so.6: version `GLIBC_2.43' not found
#     (required by mesa-26.3.1/lib/libgallium-26.3.1.so)
#
# and all the player sees is SDL's "Could not get EGL display" (Wayland) or
# "Couldn't find matching GLX visual" (X11).  It broke every tag up to r35 on
# an updated NixOS host, and a lock bump only fixes releases cut after it
# ("build(nix): bump nixpkgs to 2026-11-27 so GL loads on current NixOS").
# On any other distro there is no /run/opengl-driver at all, so a nix-built
# engine found no driver whatever.  Loading the Mesa from our own pin fixes
# both, for every tag, for good: the engine and its driver always come from
# the same nixpkgs.
#
# WHAT IS KEPT FROM THE HOST.  A host vendor that is not Mesa (NVIDIA's
# proprietary driver: Mesa cannot drive that hardware) is listed AHEAD of ours,
# so glvnd and the Vulkan loader try it first.  If it loads, the player gets
# it, exactly as before; if it cannot load here, the loaders skip it and fall
# through to our Mesa.  A host file is Mesa's when one of ours has its name
# (50_mesa.json, intel_icd.x86_64.json) or it names a Mesa library; those are
# never listed.  The one host Mesa file the Vulkan loader finds on its own,
# the device_select implicit layer, is shadowed by ours: the loader drops a
# later layer with the same name as a duplicate.
#
# ESCAPE HATCHES, per API.  HEXENWAIL_HOST_GL=1 leaves everything alone, e.g.
# for a GPU newer than our Mesa knows.  A caller that already chose EGL
# vendors (__EGL_VENDOR_LIBRARY_FILENAMES or _DIRS) keeps its GL choice, and
# one that chose Vulkan drivers (VK_DRIVER_FILES or VK_ICD_FILENAMES) keeps
# its Vulkan choice; the other API still gets our Mesa.  That is how nixGL
# composes: `nixGLNvidia hexenwail` sets the EGL list, `nixVulkanIntel
# hexenwail` only the Vulkan one.  Likewise a caller-set GBM_BACKENDS_PATH
# (even empty) is kept as its GBM choice; only an unset one is pointed at the
# bundled backend.
#
# CHILD PROCESSES.  These values are right for the engine and wrong for any
# host program it starts (the browser behind a console link would load our
# Mesa on its older glibc).  So every variable changed here is named in
# HEXENWAIL_LAUNCHER_ENV, with its prior value, if it had one, kept in
# HEXENWAIL_ORIG_<name>; Sys_OpenURL (engine/h2shared/sys_sdl.c) puts those
# back for whatever it spawns.
#
# One line on stderr says what was chosen and why, so a bug report carries it.
#
# HEXENWAIL_HOST_DRIVER_DIR overrides /run/opengl-driver.  It exists for the
# flake check (checks.portable-gl), which fakes a host with an NVIDIA vendor.

_hw_mesa=@mesa@
_hw_mesa_version=@mesaVersion@
_hw_host=${HEXENWAIL_HOST_DRIVER_DIR:-/run/opengl-driver}
_hw_gl=bundled
_hw_vk=bundled
_hw_why=
_hw_kept=

if [ -n "${HEXENWAIL_HOST_GL-}" ] && [ "${HEXENWAIL_HOST_GL-}" != 0 ]; then
	_hw_gl=host _hw_vk=host _hw_why="HEXENWAIL_HOST_GL is set"
else
	if [ -n "${__EGL_VENDOR_LIBRARY_FILENAMES-}" ] || [ -n "${__EGL_VENDOR_LIBRARY_DIRS-}" ]; then
		_hw_gl=host _hw_why="the caller chose EGL vendors"
	fi
	if [ -n "${VK_DRIVER_FILES-}" ] || [ -n "${VK_ICD_FILENAMES-}" ]; then
		_hw_vk=host _hw_why="${_hw_why:+$_hw_why; }the caller chose Vulkan drivers"
	fi
fi

# _hw_set NAME VALUE: export NAME=VALUE, recording NAME and its prior value
# for Sys_OpenURL.
_hw_set () {
	if eval "[ -n \"\${$1+set}\" ]"; then
		eval "export HEXENWAIL_ORIG_$1=\"\$$1\""
	fi
	HEXENWAIL_LAUNCHER_ENV="${HEXENWAIL_LAUNCHER_ENV:+$HEXENWAIL_LAUNCHER_ENV }$1"
	export HEXENWAIL_LAUNCHER_ENV
	eval "export $1=\"\$2\""
}

# _hw_host_only HOSTDIR OURDIR: the host's vendor files that are not Mesa's,
# each followed by ':', in sorted glob order (the order the loaders read a
# directory in).
_hw_host_only () {
	for _hw_f in "$1"/*.json; do
		[ -e "$_hw_f" ] || continue
		[ -e "$2/${_hw_f##*/}" ] && continue
		grep -q -e '-mesa-' -e '_mesa\.so' -e 'libvulkan_[a-z_]*\.so' "$_hw_f" 2>/dev/null && continue
		printf '%s:' "$_hw_f"
	done
}

# _hw_ours DIR: our files in DIR, ':'-separated.
_hw_ours () {
	_hw_l=
	for _hw_f in "$1"/*.json; do
		_hw_l=$_hw_l$_hw_f:
	done
	printf '%s' "${_hw_l%:}"
}

if [ "$_hw_gl" = bundled ]; then
	_hw_l=$(_hw_host_only "$_hw_host/share/glvnd/egl_vendor.d" "$_hw_mesa/share/glvnd/egl_vendor.d")
	_hw_kept=$_hw_kept$_hw_l
	_hw_set __EGL_VENDOR_LIBRARY_FILENAMES "$_hw_l$(_hw_ours "$_hw_mesa/share/glvnd/egl_vendor.d")"
	# GLX has no vendor list: the X server names the vendor ("mesa") and
	# libglvnd dlopens libGLX_<name>.so.0, LD_LIBRARY_PATH first.  An X
	# server on NVIDIA names "nvidia", which is not in our lib/ and is
	# still found through libGLX's own RUNPATH, /run/opengl-driver/lib.
	_hw_set LD_LIBRARY_PATH "$_hw_mesa/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
	# libgbm's backend (dri_gbm.so), for SDL's KMSDRM video driver.  Only
	# when the caller has not chosen one: overwriting a set value left no
	# way to point GBM at another backend short of HEXENWAIL_HOST_GL=1.
	if [ -z "${GBM_BACKENDS_PATH+set}" ]; then
		_hw_set GBM_BACKENDS_PATH "$_hw_mesa/lib/gbm"
	fi
fi

if [ "$_hw_vk" = bundled ]; then
	_hw_l=$(_hw_host_only "$_hw_host/share/vulkan/icd.d" "$_hw_mesa/share/vulkan/icd.d")
	_hw_kept=$_hw_kept$_hw_l
	_hw_l=$_hw_l$(_hw_ours "$_hw_mesa/share/vulkan/icd.d")
	# VK_DRIVER_FILES is the loader's name since 1.3.207; VK_ICD_FILENAMES
	# is the one older loaders read, and newer ones still honour.
	_hw_set VK_DRIVER_FILES "$_hw_l"
	_hw_set VK_ICD_FILENAMES "$_hw_l"
	# Searched before the standard paths, so our device_select layer is the
	# one loaded and the host's same-named copy is dropped as a duplicate.
	_hw_set VK_ADD_IMPLICIT_LAYER_PATH "$_hw_mesa/share/vulkan/implicit_layer.d${VK_ADD_IMPLICIT_LAYER_PATH:+:$VK_ADD_IMPLICIT_LAYER_PATH}"
fi

if [ "$_hw_gl" = host ] && [ "$_hw_vk" = host ]; then
	_hw_r="the system's"
elif [ "$_hw_gl" = host ]; then
	_hw_r="the system's for GL, bundled Mesa $_hw_mesa_version for Vulkan"
elif [ "$_hw_vk" = host ]; then
	_hw_r="bundled Mesa $_hw_mesa_version for GL, the system's for Vulkan"
else
	_hw_r="bundled Mesa $_hw_mesa_version"
fi
[ -n "$_hw_kept" ] && _hw_r="$_hw_r, after the system's non-Mesa driver(s) ${_hw_kept%:}"
if [ -n "$_hw_why" ]; then
	echo "hexenwail: GL driver: $_hw_r ($_hw_why)" >&2
else
	echo "hexenwail: GL driver: $_hw_r (HEXENWAIL_HOST_GL=1 uses the system's)" >&2
fi

unset -f _hw_set _hw_host_only _hw_ours
unset _hw_mesa _hw_mesa_version _hw_host _hw_gl _hw_vk _hw_why _hw_kept _hw_l _hw_f _hw_r
