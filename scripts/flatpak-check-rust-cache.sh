#!/usr/bin/env bash
# One-time #1988 proof, immediately after flatpak-builder@v6. Reuse its
# state and generated manifest path (part of flatpak-builder's OSTree key).
set -euo pipefail
manifest=flatpak/flatpak-github-action-modified-ci.json
ref=app/io.github.hexenwail.hexenwail/x86_64/master
tmp=$(mktemp -d)
cp "$manifest" "$tmp/original"
trap 'cp "$tmp/original" "$manifest"; rm -rf "$tmp"' EXIT

build() {
  xvfb-run --auto-servernum flatpak-builder --force-clean --disable-rofiles-fuse \
    --disable-download --ccache --arch=x86_64 --default-branch=master \
    --repo="$tmp/repo" --state-dir .flatpak-builder flatpak_app "$manifest" 2>&1 | tee "$tmp/$1.log"
  test ! -e flatpak_app/files/rust-deps
  ostree --repo="$tmp/repo" rev-parse "$ref" > "$tmp/$1.commit"
  sha256sum flatpak_app/files/bin/hexenwail
  grep -E 'Compiling engine-audio v' "$tmp/$1.log"
}

# Only the sandbox copy of the Rust engine source changes, not the checkout.
jq '.modules[-1].sources += [{type:"shell", commands:["echo // cache-reuse-probe >> engine/rust/src/lib.rs"]}]' \
  "$tmp/original" > "$tmp/edited"
cp "$tmp/edited" "$manifest"
build warm
grep 'Cache hit for rust-deps' "$tmp/warm.log"
if grep -E 'Compiling [[:alnum:]_-]+ v[0-9]' "$tmp/warm.log" | grep -vE 'Compiling engine-(audio|rs) v'; then
  echo 'error: third-party crates rebuilt after a local source change' >&2
  exit 1
fi

# Same source edit, flags and locked vendor tree, but no Rust seed or
# preload: Cargo must compile everything in the final engine module.
jq '(.modules[] | select(.name == "rust-deps")) as $deps |
    .modules |= map(select(.name != "rust-deps")) |
    .modules[-1].sources += [$deps.sources[] | select(.type == "archive" or .type == "inline")] |
    del(.modules[-1]["config-opts"], .modules[-1]["build-options"].env.HEXENWAIL_AUDIO_CONFIG)' \
  "$tmp/edited" > "$manifest"
build cold
grep 'Compiling symphonia v' "$tmp/cold.log"

# Compare the exported application, including metadata, modes and symlinks.
# Only the resolved recipe differs by construction.
ostree --repo="$tmp/repo" diff "$(<"$tmp/warm.commit")" "$(<"$tmp/cold.commit")" | tee "$tmp/diff"
if grep -Ev '^M[[:space:]]+/files/manifest\.json$' "$tmp/diff"; then
  echo 'error: warm and unseeded Flatpak payloads differ' >&2
  exit 1
fi
echo 'PASS: Rust source edit reused all registry crates; warm and unseeded Flatpak payloads match'
