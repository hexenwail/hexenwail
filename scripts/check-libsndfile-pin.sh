#!/bin/sh
# Compare the libsndfile recipes with the #168 audit. Requires jq, curl, sed,
# grep and mktemp. Exit 1 for an audit mismatch, 2 for missing inputs or data.
set -u

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd) || exit 2
doc=$root/docs/security/libsndfile-audit-2026-11.md
pkg=pkgs/by-name/li/libsndfile/package.nix

die() { echo "check-libsndfile-pin: $*" >&2; exit 2; }
version=$(sed -n 's/^Recorded pinned libsndfile version: //p' "$doc") || exit 2
backports=$(sed -n 's/^Recorded pinned backports: //p' "$doc") || exit 2
[ -n "$version" ] && [ -n "$backports" ] || die "missing audit records in $doc"
tmp=$(mktemp -d) || exit 2
trap 'rm -rf "$tmp"' EXIT

# A CVE in a comment is not a backport. For the two-part fix, require both
# patch URLs. Unrecognised references need inspection, not a green result.
marker() {
    case "$2" in
        CVE-2024-50612) commits=4755f5b ;;
        CVE-2026-37555) commits='9a82911 cdadf9a' ;;
        CVE-2025-52194) commits=7ff854d ;;
        *) commits='' ;;
    esac
    found=no
    missing=no
    for sha in $commits; do
        if grep -Eq "^[[:space:]]*url = .*libsndfile/libsndfile/commit/$sha" "$1"; then
            found=yes
        else
            missing=yes
        fi
    done
    if [ "$found" = yes ] && [ "$missing" = no ]; then
        echo yes
    elif [ "$found" = yes ] || grep -qF "$2" "$1"; then
        echo review
    else
        echo no
    fi
}

rc=0
for input in nixpkgs nixpkgs-fhs nixos-unstable; do
    if [ "$input" = nixos-unstable ]; then
        rev=$input  # Informational only: this is not a locked input.
    else
        rev=$(jq -er --arg name "$input" '.nodes[.nodes[.root].inputs[$name]].locked.rev
            | select(test("^[0-9a-f]{40}$"))' "$root/flake.lock") || die "invalid $input pin"
    fi
    recipe=$tmp/$input.nix
    curl -fsSL --retry 2 "https://raw.githubusercontent.com/NixOS/nixpkgs/$rev/$pkg" \
        -o "$recipe" || die "failed to fetch $input at $rev"
    actual=$(sed -n 's/^[[:space:]]*version = "\([0-9][0-9.]*\)";.*/\1/p' "$recipe" | head -1)
    [ -n "$actual" ] || die "no version in $input at $rev"
    printf '%s (%s): libsndfile %s\n' "$input" "$rev" "$actual"
    patches=''
    for cve in CVE-2024-50612 CVE-2026-37555 CVE-2025-52194 CVE-2024-50613 CVE-2025-56226; do
        status=$(marker "$recipe" "$cve")
        printf '  %s  %s\n' "$cve" "$status"
        case "$status" in
            yes) patches="${patches:+$patches }$cve" ;;
            review) patches="${patches:+$patches }$cve?" ;;
        esac
    done
    if [ "$input" != nixos-unstable ] && { [ "$actual" != "$version" ] || [ "$patches" != "$backports" ]; }; then
        echo "Review $input: audit expects $version with $backports ($doc)" >&2
        rc=1
    fi
done
exit "$rc"
