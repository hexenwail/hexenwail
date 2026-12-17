# Shared by the local HexenWorld drivers. Only check for candidate archives
# here, so an absent install can skip before a build or a display is needed.
# hwsv identifies the contents, including repacks with arbitrary names.
hw_has_archive() (
	shopt -s nullglob nocaseglob dotglob
	local file
	for file in "$1"/*.pak "$1"/*.pk3; do
		[[ -f $file && -s $file ]] && return 0
	done
	return 1
)

hw_require_data() {
	local dir
	[[ -n $1 ]] || { echo "${0##*/}: missing game data directory" >&2; return 1; }
	for dir in data1 hw; do
		hw_has_archive "$1/$dir" || {
			echo "${0##*/}: need retail Hexen II and HexenWorld data (no PAK or PK3 in $1/$dir)" >&2
			return 1
		}
	done
}

# Drivers that would otherwise wait for a client or a heartbeat first: run
# through FS_Init on a private, ephemeral port, stopping before map spawn.
hw_probe() (
	local tmp
	tmp=$(mktemp -d) || return 1
	trap 'rm -rf "$tmp"' EXIT
	if ! timeout -k 2 10 "$1" -basedir "$2" -userdir "$tmp" -ip 127.0.0.1 -port 0 +quit \
		</dev/null >"$tmp/output" 2>&1; then
		echo "${0##*/}: hwsv failed to initialize with $2:" >&2
		cat "$tmp/output" >&2
		return 1
	fi
)
