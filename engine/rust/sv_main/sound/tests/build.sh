#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")/../../tests" && pwd)
rust_root="$(cd "$here/../.." && pwd)"
engine="$(cd "$rust_root/.." && pwd)"
root="$(cd "$engine/.." && pwd)"

VARIANT="${VARIANT:-h2}"
OUT=${OUT:-$(mktemp -d)}
if [[ $1 == original ]]; then
    cargo build --quiet --offline --release --manifest-path "$rust_root/Cargo.toml" \
        --target-dir "$OUT/base" --features msg_io,sizebuf
    RUST_LIB=$OUT/base/release/libengine_rs.a
fi
mkdir -p "$OUT"
[ -f "$RUST_LIB" ] || { echo "error: Rust staticlib not found: $RUST_LIB" >&2; exit 2; }
[ "$VARIANT" = h2 ] || { echo "error: VARIANT must be h2 (this slice is Hexen II's alone)" >&2; exit 2; }

INCS=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
fixture=sv_main_sound_h2.c

rename() { # prefix
	local s
	for s in SV_StartParticle SV_StartParticle2 SV_StartParticle3 SV_StartParticle4 \
		SV_SoundEntityFits SV_StopSound SV_UpdateSoundPos SV_MaxSounds \
		SV_MaxDatagram SV_MaxReliableMessage SV_StartSound; do
		printf -- '-D%s=%s%s ' "$s" "$1" "$s"
	done
}
# sv_main_target.c is compiled sectioned and linked with --gc-sections: it
# carries every slice's accessors, and this harness defines only the globals
# its own slice's accessors read (E2 / slice E).
WARN=(-Wall -Wno-unused-function)
LIMIT=${HARNESS_TIMEOUT:-600}

build() { # name ieee-cflags...
	local name=$1; shift
    local -a CDEFS=(-DSERVERONLY)
	mkdir -p "$OUT/$name"
    local extra=()
    if [[ $name != replay ]]; then
	# shellcheck disable=SC2046  # rename's words are meant to split
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "$@" $(rename c_) \
		-DSV_FIXTURE="\"$here/$fixture\"" \
		-c "$here/c_ref.c" -o "$OUT/$name/c_ref.o"
        extra+=("$OUT/$name/c_ref.o")
        CDEFS+=(-DORIGINAL)
    fi
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$rust_root/world_target.c" -o "$OUT/$name/world_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-ffunction-sections -fdata-sections -c "$rust_root/sv_main_target.c" -o "$OUT/$name/sv_main_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" -O2 -g \
		-c "$here/diff_harness.c" -o "$OUT/$name/packets.o"
	cc "$@" -o "$OUT/$name/packets" "$OUT/$name/packets.o" \
		"${extra[@]}" "$OUT/$name/world_target.o" \
		"$OUT/$name/sv_main_target.o" "$RUST_LIB" -lm -Wl,--gc-sections
}
if [[ $1 == replay ]]; then build replay -O2 -g; exit 0; fi
for name in opt cov; do
    if [[ $name == opt ]]; then build opt -O2 -g; else build cov -O0 -g --coverage; fi
    timeout -k 10 "$LIMIT" "$OUT/$name/packets" > "$OUT/$name.log"
    grep -E '^(seed|packet) ' "$OUT/$name.log" >"$OUT/$name.txt"
done
cmp "$OUT/opt.txt" "$OUT/cov.txt"
(cd "$OUT/cov" && gcov -o . c_ref.o >/dev/null 2>&1) || true
gcov_file="$OUT/cov/$fixture.gcov"
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
if [ -n "$unrun" ]; then
    echo "FAIL: lines of $fixture the harness never ran:" >&2
    printf '%s\n' "$unrun" >&2
    exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of $fixture ran ($lines)"
