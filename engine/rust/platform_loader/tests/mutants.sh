#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Optional -- command runs from the private engine/rust copy. Only status 1
# means a behavioural failure; a build/link failure must return 2.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/src"
source=$rust/src/platform_loader.rs
cd "$work"
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
else
    mkdir platform_loader tests
    cp "$rust/tests/shared_abi.rs" tests/
    cp "$rust/src/lib.rs" src/
    cp -R "$here/.."/{Cargo.toml,build.rs,tests} platform_loader/
    LOADER_ROOT=$(cd "$rust/../.." && pwd)
    export LOADER_ROOT
    run=(replay)
fi
replay() {
    local args=(--release --offline --manifest-path platform_loader/Cargo.toml) features
    for features in platform_loader platform_vulkan; do
        cargo test "${args[@]}" --features "$features" --no-run || return 2
    done
    for features in platform_loader platform_vulkan; do
        cargo test "${args[@]}" --features "$features" || return 1
    done
}
cp "$source" src/
"${run[@]}"
survived=0
count=0
mutant() {
    local rc=0
    sed "$2" "$source" >src/platform_loader.rs
    if cmp -s "$source" src/platform_loader.rs; then echo "no mutation: $1" >&2; exit 2; fi
    "${run[@]}" >log 2>&1 || rc=$?
    case $rc in
        0) echo "survived: $1"; survived=$((survived+1)) ;;
        1) echo "killed: $1" ;;
        *) tail -20 log >&2; echo "invalid: $1 ($rc)" >&2; exit 2 ;;
    esac
    count=$((count+1))
}
mutant explicit-path 's/!bare_name(unsafe/false \&\& !bare_name(unsafe/'
mutant retry-directory 's/FS_ENT_FILE == 0/FS_ENT_FILE != 0/'
mutant retry-name 's/SDL_GL_LoadLibrary(local)/SDL_GL_LoadLibrary(name)/'
mutant warning 's/CON_Printf(PRINT_SAFE,/CON_Printf(0,/'
mutant version-boundary 's/>= (4, 3)/> (4, 3)/'
mutant gpu-unknown 's/of unknown version/unknown GL/'
mutant gpu-context 's/no OpenGL 4.3 context/no OpenGL context/'
mutant current 's/SDL_GL_GetCurrentContext() != context/SDL_GL_GetCurrentContext() == context/'
mutant reload 's/if unsafe { (\*entry.slot).is_none() }/if true/'
mutant required-error 's/return entry.error;/return null();/'
mutant active-texture 's/!missing(unsafe { \[glActiveTexture\] })/true/'
mutant shader-order 's/glCreateShader, glDeleteShader/glDeleteShader, glCreateShader/'
mutant shader-required 's/, glUniform1i\]/]/'
mutant fbo-required 's/, glRenderbufferStorage\]/]/'
mutant fbo-tail 's/load!(glTexImage3D);//'
mutant cache-order 's/"glProgramBinary", c"glGetProgramBinary"/"glGetProgramBinary", c"glProgramBinary"/'
mutant threads 's/if proc.is_some()/if true/'
mutant portability 's/if status >= 0/if status == 0/'
mutant extension-free 's/unsafe { SDL_free(props.cast()) }/let _ = props/'
mutant instance-flags 's/info.flags = 1;/info.flags = 0;/'
mutant destroy 's/unsafe { destroy(instance, null()) }/let _ = destroy/'
mutant unload 's/unsafe { SDL_Vulkan_UnloadLibrary() }/return;/'
mutant incomplete-limit 's/devices.as_mut_ptr()) } < 0/devices.as_mut_ptr()) } != 0/'
mutant zero-limit 's/if pr.max_2d != 0/if true/'
mutant asked 's/0x8000_0000/0x4000_0000/'
mutant optimal 's/fp.optimal \& feature/fp.linear \& feature/'
mutant depth 's/\*depth |= bits/*depth = bits/'
mutant blend 's/format_mask(blends, 0x100,/format_mask(blends, 0x1000,/'
mutant feature-index 's/f\[16\] != 0/f[15] != 0/'
mutant incomplete-features 's/if status != 0 || n/if status < 0 || n/'
mutant sixteen 's/n > devices.len()/n >= devices.len()/'
mutant missing-features 's/unwrap_or(-1)/unwrap_or(0)/'
echo "killed $((count-survived))/$count mutants"
((survived == 0))
