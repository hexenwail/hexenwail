#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# An alternate runner after -- must accept --no-run to compile and link only.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
port=engine/rust/platform_input
src=engine/rust/src
mkdir -p "$src" "$port"
ln -s "$root/"{common,oslibs} .
ln -s "$root/engine/"{hexen2,h2shared,hexenworld} engine/
cp -r "$root/$src/"{lib.rs,platform_flags.rs,platform_input.rs,platform_input,cvar.rs} "$src/"
cp -r "$here" "$port/"
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
    cp "$root/engine/rust/"{Cargo.toml,build.rs} engine/rust/
else
    mkdir -p engine/rust/tests
    cp "$here/../../tests/shared_abi.rs" engine/rust/tests/
    cp "$here/../"{Cargo.toml,build.rs} "$port/"
    run=(cargo test --release --offline --manifest-path "$port/Cargo.toml")
fi
compile() {
    if ! "${run[@]}" --no-run >build.log 2>&1; then
        cat build.log >&2
        exit 2
    fi
}
compile
"${run[@]}"
killed=0
survived=0
mutant() {
    local file=$src/$1 name=$2
    sed "$3" "$root/$file" > "$file"
    if cmp -s "$root/$file" "$file"; then
        echo "mutation didn't apply: $name" >&2
        exit 2
    fi
    compile
    if "${run[@]}" >run.log 2>&1; then
        echo "survived: $name" >&2
        survived=$((survived + 1))
    elif grep -Eq 'test result: FAILED|differ: byte|Assertion .* failed' run.log; then
        printf 'killed: %s (%s)\n' "$name" "$(grep -m1 -E 'panicked at|differ: byte|Assertion .* failed' run.log)"
        killed=$((killed + 1))
    else
        cat run.log >&2
        exit 2
    fi
    cp "$root/$file" "$file"
}
event() { mutant platform_input.rs "$@"; }
pad() { mutant platform_input/devices.rs "$@"; }
move() { mutant platform_input/motion.rs "$@"; }
event physical 's/97 + scan/98 + scan/'
event keypad 's/if num =>/if !num =>/'
event destination 's/keyboard(e, game != 0)/keyboard(e, Key_IsGameKey() != 0)/'
event touch-limit 's/1\.\.=DPAD_RIGHT/1..DPAD_RIGHT/'
event framebuffer 's/menu_mouse_x = fx/menu_mouse_x = x/'
event stationary 's/!= 0 \&\& moved/!= 0 || moved/'
event secondary-click 's/reason = Some(c"menu navigation");/reason = None;/'
event focus-clear 's/return CLEAR;/return 0;/'
event wheel-debt 's/\*debt += e.wheel/*debt = e.wheel/'
event fling-cap 's/e.cursor < 32/e.cursor < 30/'
event mode-change 's/changing_mode || e.wheel/e.wheel/'
event dpi-resize 's/ | 0x214//'
pad init-failure 's/!unsafe { SDL_InitSubSystem(GAMEPAD) }/unsafe { SDL_InitSubSystem(GAMEPAD) }/'
pad list-failure 's/Gamepads: could not list devices/Gamepads: none/'
pad open-failure 's/Gamepad open failed/Open failed/'
pad gyro-enable 's/PAD.gyro = SDL_SetGamepadSensorEnabled/PAD.gyro = !SDL_SetGamepadSensorEnabled/'
pad unplug 's/in_gamepad.integer } != 0 { unsafe { setup_pad(); }/in_gamepad.integer } == 0 { unsafe { setup_pad(); }/'
pad explicit-none 's/joy_device.value as i32 != -1/joy_device.value as i32 != -2/'
pad led-clamp 's/clamp(0, 255)/clamp(0, 254)/'
pad rumble-gate 's/|| motion::calibrating() //'
pad foreign-pad 's/pad.id == e.which) {/pad.id != e.which) {/'
pad hat-reservation 's/{ 28 } else/{ 29 } else/'
pad virtual-remove 's/slots\[j + 1\]/slots[j]/'
move filter 's/\* 0.5; }/* 0.25; }/'
move noclip 's/\*in_client.movetype == NOCLIP/*in_client.movetype != NOCLIP/'
move camera 's/cmd.write_bytes(0, 1)/cmd.write_bytes(1, 1)/'
move touch-invert 's/if invert { -speed/if !invert { -speed/'
move analog-rate 's/side = sample.movement/side += sample.movement/'
move trigger-edge 's/if old != down {/if old == down {/'
move flick-time 's/dt \/ self.time/dt * self.time/'
move flick-recenter 's/delta \* self.recenter/delta * 0.5 * self.recenter/'
move calibration 's/SAMPLES: u32 = 300/SAMPLES: u32 = 301/'
move paused 's/|| \*in_client.paused != 0 //'
move gyro-axis 's/gyro_turning_axis.integer } != 0/gyro_turning_axis.integer } == 0/'
move relative-rate 's/rate = 180\.;/rate = 90.;/'
echo "platform_input: $killed mutants killed, $survived survived"
(( survived == 0 ))
