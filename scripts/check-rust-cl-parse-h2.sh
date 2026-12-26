#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-cl-parse-h2.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/cl_parse_h2/tests
cc=${CC:-cc}
flags=(-std=gnu11 -O2 -Wall -Werror -Icommon -Iengine/h2shared -Iengine/hexen2 -Iengine/rust -DTRACE_PARSER)
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work" --features cl_parse_h2,strlcpy
lib=$work/release/libengine_rs.a
for target in WEBSOFT GLQUAKE; do
    dir=$work/$target
    mkdir "$dir"
    for file in callbacks diff; do
        "$cc" "${flags[@]}" -D"$target" -Wextra -c "$src/$file.c" -o "$dir/$file.o"
    done
    for decoder in original port; do
        input=$src/original.c
        if [[ $decoder == port ]]; then input=engine/hexen2/cl_parse.c; fi
        "$cc" "${flags[@]}" -D"$target" -c "$input" -o "$dir/$decoder.o"
        "$cc" -Wl,--gc-sections "$dir"/{callbacks,diff}.o "$dir/$decoder.o" "$lib" -lm -o "$dir/$decoder"
        timeout 8 "$dir/$decoder" "$@" > "$dir/$decoder.trace"
    done
    diff -u "$dir/original.trace" "$dir/port.trace"
    echo "$target: $(tail -1 "$dir/port.trace"), $(wc -l < "$dir/port.trace") identical C/Rust trace lines"
    timeout 8 "$dir/port" truncated-item > "$dir/item.trace"
done
if [[ $# != 0 ]]; then exit 0; fi

# Former test_quake_fixtures wrong-gamecode mutant. Change the Rust decision
# alone. The illegal finale must stop before the text is read. Compare traces
# rather than accepting a failed build, timeout or crash as mutant rejection.
cp engine/rust/src/{lib,msg_io,sizebuf,strlcpy}.rs "$work/"
sed 's/FS_QuakeMode() != QUAKEMAPS/FS_QuakeMode() == -QUAKEMAPS/' \
    engine/rust/src/cl_parse_h2.rs > "$work/cl_parse_h2.rs"
rustc --edition=2021 --crate-type=staticlib -Cpanic=abort -O \
    --cfg 'feature="cl_parse_h2"' --cfg 'feature="msg_io"' --cfg 'feature="sizebuf"' \
    --cfg 'feature="strlcpy"' "$work/lib.rs" -o "$work/mutant.a"
"$cc" "$dir"/{callbacks,diff,port}.o "$work/mutant.a" -lm -o "$work/mutant"
timeout 8 "$work/mutant" > "$work/mutant.trace"
if cmp -s "$dir/original.trace" "$work/mutant.trace"; then
    echo 'Quake finale mutant survived' >&2
    exit 1
fi
echo 'Wrong-gamecode Quake finale mutant rejected'
