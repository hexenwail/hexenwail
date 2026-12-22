#!/usr/bin/env bash
# Unix userdir regression (#841). Run from a checkout with retail data:
#   nix shell nixpkgs#bubblewrap --command bash tools/userdir-check.sh \
#     result-h2ded/bin/h2ded result-hwsv/bin/hwsv ~/hexen2
# The client in -dedicated mode can stand in for h2ded. No display needed.
set -Eeuo pipefail

h2=$(realpath -e "${1:-result-h2ded/bin/h2ded}")
hw=$(realpath -e "${2:-result-hwsv/bin/hwsv}")
. "$(dirname "$0")/../scripts/lib/hw-data.sh"
data=${3-$HOME/hexen2}
hw_require_data "$data" || exit 2
data=$(realpath -e "$data")
# HOME alone does not redirect getpwuid(). Overlay the account's actual home
# inside bubblewrap; nothing else on the host, including the paks, is writable.
home=$(getent passwd "$(id -u)" | cut -d: -f6)
[[ $home == /* && $home != / && -x $h2 && -x $hw ]] || {
    echo 'Need a passwd home and both binaries' >&2; exit 2;
}
work=$(mktemp -d /tmp/userdir-check.XXXXXXXX)
trap 'rm -rf "$work"' EXIT
trap 'echo "FAIL: $BASH_COMMAND" >&2; cat "$work/output" >&2' ERR

profile() {
    root=$work/$1
    mkdir -p "$root/game"
    sandbox=(bwrap --die-with-parent --unshare-net --ro-bind / / --dev /dev --proc /proc
             --bind "$root" "$home" --ro-bind "$data" "$home/game" --chdir "$home"
             --setenv HOME "$home" --unsetenv XDG_DATA_HOME
             --setenv SDL_VIDEODRIVER offscreen --setenv SDL_AUDIODRIVER dummy)
    if (( $# > 1 )); then sandbox+=(--setenv XDG_DATA_HOME "$2"); fi
}

# Both engines process +commands after filesystem initialization, before the
# default map. Check the actual log destination, not just the announced path.
launch() {
    local engine=$1 expected=$2 log
    shift 2
    if [[ $engine == "$hw" ]]; then
        log=$root/$expected/hw/hwsv.log
        set -- "$@" +logfile
    else
        log=$root/$expected/qconsole.log
        set -- -dedicated 4 "$@"
    fi
    rm -f "$log"  # a previous launch in this profile must not satisfy the check
    timeout -k 2 10 "${sandbox[@]}" "$engine" -basedir "$home/game" \
        -ip 127.0.0.1 -port 28841 "$@" +quit >"$work/output" 2>&1
    if [[ $engine == "$hw" ]]; then
        grep -aFq 'Shutting down.' "$log"
    else
        grep -aFxq -e "userdir is: $home/$expected" -e "User directory: $home/$expected" "$log"
    fi
    printf '%s: %s -> %s/%s\n' "${root##*/}" "${engine##*/}" "$home" "$expected"
}

profile fresh "$home/new/data"
launch "$h2" new/data/hexen2
printf 'keep\n' >"$root/new/data/hexen2/marker"
launch "$hw" new/data/hexen2
[[ ! -e $root/.hexen2 ]]
launch "$h2" new/data/hexen2
grep -Fxq keep "$root/new/data/hexen2/marker"

profile legacy "$home/new/data"
mkdir "$root/.hexen2"
printf 'keep\n' >"$root/.hexen2/marker"
launch "$hw" .hexen2
launch "$h2" .hexen2
launch "$hw" chosen/nested -userdir "$home/chosen/nested"
launch "$h2" chosen/nested -userdir "$home/chosen/nested"
grep -Fxq keep "$root/.hexen2/marker"
[[ ! -e $root/new ]]

profile hw-first "$home/new/data"
launch "$hw" new/data/hexen2
[[ ! -e $root/.hexen2 ]]

for mode in unset empty relative; do
    case $mode in
        unset)    profile "$mode" ;;
        empty)    profile "$mode" '' ;;
        relative) profile "$mode" relative/data ;;
    esac
    launch "$hw" .local/share/hexen2
    launch "$h2" .local/share/hexen2
    [[ ! -e $root/.hexen2 && ! -e $root/relative ]]
done
echo 'PASS: Unix user directories stay consistent across H2 and hwsv'
