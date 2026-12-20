#!/usr/bin/env bash
# Usage: bash playground-build.sh /absolute/path/to/pr output.hwp
# The only output from untrusted code is a length-prefixed JS + WASM stream.
set -euo pipefail

# Use the same emsdk version as pages.yml and the trusted Rust pin. Fetch
# SDL3 before introducing PR sources so compilation needs no network.
trusted=$(cd "$(dirname "$0")/.." && pwd)
rust=$(sed -n 's/^channel *= *"\(.*\)"/\1/p' "$trusted/engine/rust/rust-toolchain.toml")
[[ $rust =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
docker build --build-arg RUST="$rust" -t playground-builder - <<'DOCKER'
FROM docker.io/emscripten/emsdk:4.0.23@sha256:86537645c51e44899812d29820ee3b64b96c321ebb2aba4416a04ceeb1bcde62
ARG RUST
ENV PATH=/root/.cargo/bin:$PATH
RUN curl -fsS https://sh.rustup.rs -o /tmp/rustup.sh && \
    sh /tmp/rustup.sh -y --profile minimal --default-toolchain "$RUST" --target wasm32-unknown-emscripten && \
    echo 'int main(void) { return 0; }' | emcc -x c - -sUSE_SDL=3 -o /tmp/warmup.js
DOCKER

# No Actions commands from compiler output either. Bound both streams and
# show diagnostics only on failure, with workflow command processing off.
log=$(mktemp)
trap 'rm -f "$log"' EXIT
if ! (
    ulimit -f 32768
    tar -C "$1" --exclude=.git -cf - . |
        docker run --rm -i --network=none --cap-drop=ALL --security-opt=no-new-privileges \
        --pids-limit=512 playground-builder bash -euc '
            tar --no-same-owner -xf - >&2
            bash scripts/wasm-build.sh webgl2 engine/build >&2
            cd engine/build/bin
            python3 -c "import pathlib, struct, sys
js = pathlib.Path(\"hexenwail.js\").read_bytes()
sys.stdout.buffer.write(struct.pack(\"<I\", len(js)) + js)"
            cat hexenwail.wasm
        ' > "$2" 2> "$log"
); then
    marker=$(openssl rand -hex 24)
    echo "::stop-commands::$marker"
    tail -c 8192 "$log"
    printf '\n::%s::\n' "$marker"
    exit 1
fi
