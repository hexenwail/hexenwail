#!/usr/bin/env bash
# Add the Flathub remote to a flatpak installation, idempotently.
#
# Usage: scripts/flathub-remote-add.sh FLATPAK_COMMAND...
#   e.g. scripts/flathub-remote-add.sh sudo flatpak --system
#        scripts/flathub-remote-add.sh flatpak --user
#
# The usual one-liner adds the remote from the .flatpakrepo descriptor.  That
# descriptor is only a URL, a title and the base64 of flathub.gpg, and its
# host can break while the repo itself is healthy: in December 2026
# flathub.org/repo/flathub.flatpakrepo 301'd to a dl.flathub.org URL that 301'd
# to itself, and every CI flatpak job failed on "[47] Number of redirects hit
# maximum amount" while dl.flathub.org/repo/{config,summary,flathub.gpg} all
# served 200.  So on failure this adds the same remote directly from the repo
# URL and that key.  GPG verification stays on either way.
set -euo pipefail

if [ "$#" -eq 0 ]; then
  echo "usage: $0 FLATPAK_COMMAND..." >&2
  exit 2
fi
flatpak=("$@")

descriptor=https://flathub.org/repo/flathub.flatpakrepo
repo_url=https://dl.flathub.org/repo/
key_url=https://dl.flathub.org/repo/flathub.gpg

# A failed remote-add writes nothing, so an existing remote was added whole.
# Checked here so a restored installation never touches the network for it;
# if such a remote cannot reach Flathub, the install that follows fails and
# the caller's retry/wipe path starts over without it.
if "${flatpak[@]}" remotes --columns=name | grep -qx flathub; then
  echo "flathub remote already configured"
  exit 0
fi

if "${flatpak[@]}" remote-add --if-not-exists flathub "$descriptor"; then
  exit 0
fi

echo "::warning::could not add Flathub from $descriptor; adding $repo_url with the key from $key_url instead"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
key="$tmp/flathub.gpg"
curl -fsSL --retry 3 --retry-delay 5 --retry-all-errors --max-redirs 5 \
  --proto '=https' --proto-redir '=https' \
  -o "$key" "$key_url"
# Flathub's key is a 2844-byte binary OpenPGP public key.  The bounds reject an
# empty or truncated download; flatpak itself rejects anything that is not a
# key.
size=$(wc -c <"$key")
if [ "$size" -lt 512 ] || [ "$size" -gt 65536 ]; then
  echo "error: $key_url returned $size bytes, which is not a plausible OpenPGP key" >&2
  exit 1
fi
"${flatpak[@]}" remote-add --if-not-exists --title=Flathub \
  --gpg-import="$key" flathub "$repo_url"
