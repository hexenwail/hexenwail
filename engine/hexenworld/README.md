# HexenWorld (hwsv)

Raven's QuakeWorld-derived multiplayer fork of Hexen II: a separate engine with
its own protocol, gamecode (`hwprogs.dat`), client prediction and master
server, sharing `h2shared` with Hexen II.

`engine/hexenworld/` holds the dedicated server (`hwsv`) and the shared
HexenWorld protocol/transport. There is no standalone `hwcl` or `glhwcl`;
HexenWorld client networking is a protocol mode of Hexenwail itself. The master
server and helper tools (`hwmaster`, `hwmquery`, `hwrcon`, `hwterm`) are built
from `hw_utils/` by `nix build .#utils`.

## Building

`hwsv` is behind a CMake option, default OFF, which must be set at configure
time:

    cmake -DBUILD_HEXENWORLD=ON ...

or via the flake:

    nix build .#hwsv

The HexenWorld client transport is built in by default
(`-DUSE_HEXENWORLD_CLIENT=OFF` disables it). Connect with:

    connect hw://server.example:26950

or from the menu: Multiplayer → Join a Game → HexenWorld. That screen lists
servers this client has connected to (archived in `hw_server1`..`hw_server8`),
opens a connect dialog for a new address, and reaches player setup, where the
Hostname row becomes a Spectator toggle (`hw_spectator`, read at connect, not
archived because it doubles as the spectator password). There is no
master-server browser yet. While connected, `name`, `color` and `playerclass`
reach the server as `setinfo`. Other server commands (`say`, `say_team`,
`kill`, `cmd <anything>`) go out as HexenWorld string commands.
`scripts/hw-cmd-check.sh` checks that on a live server (#212).

The client completes the connection handshake through spawn and begin for
protocols 24/25/26/100, then plays: players, packet entities, projectiles,
temp entities and effects reach the normal renderer through `cl_hw.c` and
its `cl_hw_*.inc` parts. `tools/hw-drive.sh` runs a connected client
against a local `hwsv` and screenshots it in game.

Before signon the client sends an empty netchan packet every frame to carry
the handshake. Once signed on it sends a move every tick and nothing else, so
hwsv's lost-move recovery, which counts lost packets, counts lost moves (#652).
`tools/test_hw_keepalive_recovery.py` is its CI gate. A reliable message too
large to leave room for the move sends without it, and the netchan's
`Transmit` reports that, so the client does not count the move as sent
(`tools/test_hw_transmit_payload.py`).

## Client movement prediction

The client predicts its own movement with `engine/hexenworld/shared/pmove.c`,
the `PlayerMove()` hwsv runs. Each command it sends is kept in a ring under the
netchan sequence it went out with. A server packet's header names the newest
client packet the server had read (`incoming_acknowledged`), and the local
player's `svc_playerinfo` in it is the state after those commands. Every
rendered frame the client starts from that state, re-runs every newer command,
and then runs the newest command's input for the part of a tick the frame is
into. `engine/hexen2/cl_hw_predict.inc` holds the ring, the replay and the
correction blend (#650).

The ring stores each command as hwsv decodes it: moves in steps of four, and
angles at Angle16 precision. The replay collides with what hwsv's
`AddLinksToPmove` gives `PlayerMove`: the brush entities the client has been
sent (doors, plats, trains) and the other living players as boxes. The
nearest 63 within reach are used. The client cannot see `.solid`, so a brush
entity the server treats as non-solid still blocks the prediction, as in
QuakeWorld. When three acks in a row are each more than 2 units off, the
replay stands down to the old single step for half a second and stays down
while the errors last. That happens when something solid is missing from the
client's view, or when a mover has moved since the client last heard about
it. A tick choked by the netchan's rate limit sends nothing, so while it lasts
the drawn position holds rather than stepping back. An `impulse` sampled on a
choked tick is held and goes out, once, in the next command that leaves (#570).
So is an attack or jump press: a tap that starts and ends inside a choked
window still reaches the server, once. Only the press is held; a key released
inside the window goes out released (#659).

| cvar | default | |
|---|---|---|
| `hw_predict` | 1 | 0 goes back to the old single step: the server state plus the one command being sent |
| `hw_predict_smooth` | 0.1 | seconds for a correction to fade to 1/e; 0 snaps. A correction over 64 units (a teleport) or a respawn always snaps |
| `hw_predict_trace` | 0 | one console line per frame and per ack, read by `tools/hw_predict_trace.py` |

The replay carries the movement state hwsv keeps between commands but never
sends. A water jump's timer is seeded at each ack from the client's own
replay, and hwsv keeps it per player. The teleport lock, during which hwsv
ignores the move keys after a teleporter, a water jump or a freeze, comes from
the `SC1_TELEPORT_TIME` bit on the reliable stream. It holds for 2 s, as in
Raven's client, and ends at the first reliable message without the bit (#652).
`tools/test_hw_pmove_carry.py` runs the real `pmove.c` on both sides to check
it.

`tools/hw-predict-check.sh` walks on a local hwsv with the trace on and
summarises it. `WALK=tools/hw-predict-door.steps MAP=egypt7 FACE=x:-1702`
pushes into a closed door instead and checks that the client never draws the
player past its face. With `DELAY=50ms` it runs behind netem latency inside a private
user and network namespace, with no root needed. `tools/test_hw_predict_replay.py`
is the CI gate for the ring and the replay, `tools/test_hw_impulse_hold.py` for
the held impulse, `tools/test_hw_tap_hold.py` for the held attack and jump
presses.

## Runtime data

`hwsv` needs three things, none of which are in this repository.

### 1. Hexen II retail data — `data1/pak0.pak`, `data1/pak1.pak`

From your own Hexen II copy (not redistributable), patched to v1.11. A CD install needs uHexen2's `h2patch` for that; it ships with its `patchdat/` files in the [Hammer of Thyrion 1.5.9 packages](https://sourceforge.net/projects/uhexen2/files/Hammer%20of%20Thyrion/1.5.9/). Without it:

    FATAL ERROR: Unable to find a proper Hexen II installation.

Expected MD5s:

    c9675191e75dd25a3b9ed81ee7e05eff  data1/pak0.pak
    c2ac5b0640773eed9ebe1cda2eca2ad0  data1/pak1.pak

### 2. HexenWorld data — `hw/pak4.pak`

Freely redistributable (Raven's free beta add-on) and not on any CD. Hammer of
Thyrion distributes it:

    https://sourceforge.net/projects/uhexen2/files/Hexen2%20GameData/hexenworld-pakfiles/

    curl -LO .../hexenworld-pakfiles-0.15.tgz
    tar xzf hexenworld-pakfiles-0.15.tgz    # yields hw/pak4.pak
    md5sum hw/pak4.pak                      # 88109ee385d9723ac5f1015e034a44dd

Put it in your game installation's `hw/` directory; do not commit it. Without
it the server stops with "You must have the HexenWorld data installed". The
engine also accepts the older 0.11 and 0.09 betas; prefer 0.15.

### 3. HexenWorld gamecode — `hw/hwprogs.dat`

Built from this tree, and nothing to install if you run the bundled server:

    nix build .#hwsv-bundled

It carries `share/hexenwail/hw/hwprogs.dat`, and `hwsv` loads that copy by
itself when the gamedir holds none. The log names where the bytes came from:

    Gamecode: hwprogs.dat from .../bin/../share/hexenwail/hw/hwprogs.dat (HW/v0.15, file crc 37917)

A `hw/hwprogs.dat` in the gamedir always wins over the bundled one, so a
server that wants different gamecode just installs it there:

    nix build .#gamecode
    install -Dm644 result/share/hexenwail/hw/hwprogs.dat <gamedir>/hw/hwprogs.dat

`-vanillaprogs` turns the bundled fallback off. A bare `.#hwsv`, with neither
copy, still stops with:

    SV_Error: PR_LoadProgs: couldn't load hwprogs.dat

The bundle holds no `siege/hwprogs.dat`: under `-game siege` the gamedir must
supply one. `hwsv` never falls back to `hw`'s bytecode for another gamedir.

### 4. String table: nothing to install

Obituaries, pickups and "joined the game" are indexed prints: line numbers
into HexenWorld's `strings.txt`. That table is not Hexen II's. `STR_SUICIDES`
is line 468, and the obituaries run to 592, while data1's table has 409
lines and portals' 562. Siege has its own table. No pak ships one.

A legacy install (retail `data1` plus `hw/pak4.pak`) needs no extra file.
Both `hwsv` and the client carry HW's and Siege's tables compiled in
(`engine/h2shared/hw_strings_data.h`, generated from `gamecode/res/` by
`scripts/gen_hw_strings.py`; CI fails if it goes stale). A copy on disk still
wins, so a mod can edit its table. The lookup order:

1. An installed copy in the server's gamedir (`siege/`, `hw/`, or a mod).
2. The copy shipped beside the engine for that gamedir
   (`share/hexenwail/{hw,siege}/strings.txt`), client and hwsv-bundled alike.
3. For a mod stacked on hw, an installed copy in hw.
4. The shipped hw copy.
5. The compiled-in table.

Neither ever uses data1's or portals' table (#214).

## Verified bringup

With all three in place, from the game installation directory:

    $ hwsv +map demo1
    HexenWorld server 0.29 (Linux)
    ...
    IP address 0.0.0.0:26950
    UDP Initialized
    ======== HexenWorld Initialized ========
    Gamecode: hwprogs.dat from .../hw/hwprogs.dat (HW/v0.15, file crc 9155)

The server then serves on UDP 26950.

A fatal error goes to unbuffered stderr while the banner is buffered stdout, so
the error can appear *above* the banner. That does not mean it happened first.

## Headless checks

Both need the retail data above and skip (exit 77) without it, so CI cannot
run them. Run them locally after touching the HexenWorld client:

- `scripts/hw-smoke.sh`: signon, broadcast, map change, Siege, mod download.
- `scripts/hw-hud-check.sh`: the HUD status icons on screen (#211). The net
  icon must be absent on a live session, drawn while the server is
  SIGSTOPped, and clear again after SIGCONT. The spawn-protection rook must
  appear at spawn and be gone once spawn protection ends. Icons are matched against the pics
  in your own paks (`scripts/wadpic2ppm.py`, `scripts/hudicon-score.py`).

      nix build .#default .#hwsv-bundled -o result
      nix shell nixpkgs#xorg-server nixpkgs#xdotool nixpkgs#imagemagick \
        nixpkgs#bubblewrap nixpkgs#python3 nixpkgs#util-linux --command \
        scripts/hw-hud-check.sh --basedir ~/hexen2 \
          --client result/bin/hexenwail --server result-1/bin/hwsv

## Not yet done

See GitHub issue #35.

- A harness that starts `hwmaster` plus two `hwsv` instances and asserts the
  heartbeat.
- Full parsing of HexenWorld server messages in the Hexenwail client.
- Whether this engine's modern wire extensions ride over the HexenWorld
  protocol. Undecided; `hwsv` must not silently drop clients that advertise
  them.
