#!/usr/bin/env bash
set -eu
units=${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user
root=$(git rev-parse --show-toplevel)
mkdir -p "$units"
install -m 755 "$(dirname "$0")/worktree-gc.py" "$units/hexenwail-gc.py"
cat > "$units/hexenwail-gc.service" <<EOF
[Unit]
Description=Collect idle Hexenwail worktrees and build scratch

[Service]
Type=oneshot
WorkingDirectory=$root
Environment="PATH=$(dirname "$(command -v git)"):$(dirname "$(command -v du)"):/usr/bin:/bin"
Environment="TMPDIR=${TMPDIR:-/tmp}"
ExecStart=$(command -v python3) "$units/hexenwail-gc.py" --apply
Nice=15
EOF
cat > "$units/hexenwail-gc.timer" <<'EOF'
[Unit]
Description=Daily Hexenwail disk maintenance

[Timer]
OnCalendar=daily
Persistent=true
RandomizedDelaySec=30m

[Install]
WantedBy=timers.target
EOF
systemctl --user --root=/ enable hexenwail-gc.timer
systemctl --user daemon-reload
systemctl --user restart hexenwail-gc.timer
