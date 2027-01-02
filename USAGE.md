# Usage

## Menu size and contrast

In **Options → Display → Misc → Menu Scale**, **Auto** (`scr_menuscale 0`)
uses whole steps of 360 lines after 2D aspect correction. With square pixels
that gives 2× at 720p and 900p, 3× at 1080p, 4× at 1440p and 6× at 4K.
Choose 1× through 8× manually where the full menu fits (up to 7× at 4K).
If you shrink the window, the game uses a smaller scale as needed and restores
your choice when there is room. HUD and console size are independent.
The web software renderer uses its native 1× menu.

Type in **Game**, **Display**, **Rendering** or **Misc** to filter the
settings. When **No matches** appears, Enter and Left/Right leave settings
alone. Backspace edits the search; Escape clears it before leaving the menu.

`scr_conspeed` sets how fast the console slides, in pixels per second
(default `2000`, Ironwail's, and saved). Set `scr_conspeed 0` to open and
close the console instantly. Negative values also skip the slide. The old
Hexen II slide is `scr_conspeed 300`. Timed demos always skip the slide.

Adjust **Options → Display → Backdrop Dim**
to change the contrast behind the lettering, or set it to zero to remove the
shading.

**Options → Display → Contrast** brightens the entire picture, including
the HUD, before the Brightness (gamma) adjustment. `contrast 1` is neutral;
`contrast 2` doubles each colour channel, so highlights can lose detail.
This also works in the web software renderer.

FPS, clock and speed readouts sit beside the status bar when they fit.
On narrower screens they move above the skulls, including when you expand
the bar with `+showinfo`.

## Console diagnostics

Open the console with the grave key (`` ` ``) during play. Startup shows
which game, video driver and audio devices are in use. For details without
restarting, enter a command:

| Command | What it shows |
| --- | --- |
| `sysinfo` | Engine version, game directories, system and device summary |
| `gl_info` | Graphics driver, capabilities and renderer settings |
| `soundinfo` | Audio device, format and music configuration |
| `shader_info` | Shader programs and cache statistics |
| `startup_info` | Startup phases and frame presentation times |
| `map_info` | Current map and resource counts |
| `gamecode_info` | Local server's gamecode file, identity and checksum |

Available details depend on the renderer and enabled devices. A report
requested during startup only includes phases that have finished.

Use `developer 1` for more detail or `developer 2` for individual shader
loads and timings. Return to `developer 0` for normal play. To include the
start of the session, launch with `-developer` or `-trace` respectively.
Use `-devlog` to include diagnostic messages in `qconsole.log` in the user
directory without showing them during play. Review paths and other personal
information before sharing a log.

## Release notes

Find release notes and downloads on the [Hexenwail releases page](https://github.com/hexenwail/hexenwail/releases).
The game does not check for updates.

## Screenshots

F12 saves a PNG on GPU renderers or a PCX in the web software renderer.
To choose a format for one shot, enter `screenshot png`, `screenshot tga`
or `screenshot jpg 95` in the console. JPEG quality ranges from 1 to 100
and defaults to 90. The software renderer also accepts `screenshot pcx`.

Set `cl_screenshotname "shots/%map%/view"` to group captures by map.
Leave off the extension. Repeating a name adds a number instead of
overwriting the previous shot.

## HDR

`r_hdr 1` renders the 3D view into a floating-point target and
tonemaps it (ACES) at the end, so lights brighter than white keep their
colour instead of clipping. `r_hdr_exposure` (default 1) scales the
frame before the tonemap. **Options > Display > Rendering > HDR
Tonemap** has both. It needs float render targets: every desktop GPU,
`-gpu`, and browsers with `EXT_color_buffer_float`.

### Auto exposure

With HDR on, the view can adapt to the light like an eye, FTEQW's
`r_hdr_irisadaptation`. In a dark corridor the picture brightens over a
few seconds. Step out into daylight and it is blown out for a moment,
then settles. It is off by default:

```
r_hdr 1
r_hdr_irisadaptation 1                 // 0 off, 1 on
r_hdr_irisadaptation_multiplier 2      // how bright it aims for
r_hdr_irisadaptation_minvalue 0.5      // the darkest it scales the view
r_hdr_irisadaptation_maxvalue 4        // the brightest
r_hdr_irisadaptation_fade_up 0.1       // exposure per second, into the dark
r_hdr_irisadaptation_fade_down 0.5     // exposure per second, into the light
```

or **Options > Display > Advanced Graphics > Auto Exposure**. The
tuning cvars and their defaults are FTEQW's.

- It measures the frame you see: the average brightness of the 3D view
  (a geometric mean, so a few bright lamps do not dominate), not the HUD
  or the status bar. FTEQW measures the light at your feet instead.
- It aims for `multiplier / (frame / 0.04)`, held between the min and the
  max. At the default 2 a lit room of demo1 stays where it was (scale 1),
  a dark corridor is lifted to 4, and the brightest rooms come down
  toward 0.5.
- The fades are FTEQW's: the scale moves at most `fade_up` per second as
  it brightens and `fade_down` per second as it darkens, so it takes
  about 6 seconds to settle in daylight after a dark corridor, and about
  30 to fully open up again in the dark. The frame rate does not change
  how fast.
- It snaps instead of fading on a new map, when you turn it on, and after
  half a second without a 3D view (a menu, a loading screen).
- It scales the 3D view only, on top of `r_hdr_exposure`, before bloom
  and the tonemap. The HUD and menus keep their brightness.
- With `r_hdr 0`, or where float targets are missing, it does nothing.
  An 8-bit frame has already clipped its highlights, so there is nothing
  left to measure them by.
- `r_hdr_irisadaptation_status` prints the current scale, what it is
  heading for and the frame's measured brightness. Under `-gpu` it can
  say only that it is running.
- Desktop GL, the GLES/WebGL2 tier and `-gpu` all run it. The software
  renderer has no HDR. Measuring costs about 0.06 ms a frame at
  1920x1080 on an RTX 3060. Applying it costs nothing extra, since the
  scale rides on the copy of the 3D view the frame makes anyway.

## Inspect an entity

In a local single-player game, enter `r_showfields 1` and aim at a monster,
door or pickup. The panel lists the edict number and nonzero gamecode
fields for the first entity whose bounding box the aim ray enters. It can
pick an entity behind a wall. You don't need to turn on wireframe boxes.

Use `r_showfields_align 0` to put the list beside the crosshair or
`r_showfields_align 1` (the default) to stack it above the corner readouts.
`r_showfields 0` closes the panel.

To isolate models in single-player, use `r_drawworld 0`. This hides the
map surfaces but keeps visible entities, including moving doors, and your
weapon. It doesn't reveal entities outside the map's visibility set.
Use `r_drawworld 1` to bring the map back.

## Quake

Put Quake's `id1` folder in your Hexen II folder, next to `data1`, then
open **Mods > Quake**. You need the registered Hexen II data and your own
copy of Quake. Hexenwail does not ship any Quake data.

```
hexen2/
  data1/      Hexen II
  portals/
  id1/        Quake: PAK0.PAK, and PAK1.PAK for registered Quake
```

Every mode mounts `PAK0.PAK`, then `PAK1.PAK`, `PAK2.PAK` and so on from
the same folder, as Ironwail does. Each is looked for in upper case and
in lower case, and the first missing one ends the list. A later PAK
overrides an earlier one. Registered Quake's `PAK1.PAK` brings episodes
2 to 4, `end`, and the monsters shareware lacks. The menu says
"Found Quake (registered)" when the PAKs hold id's `gfx/pop.lmp`, the
same check Quake makes. A path to `PAK0.PAK` mounts its siblings as
well; a PAK with any other name is mounted alone. The 2021 rerelease's
`id1` (its single `pak0.pak` holds all four episodes) runs every mode
(#1191, #1291). **Quake maps** plays Hexen II's own gamecode on its maps,
and the other modes run the rerelease's own `progs.dat`. For the
original game instead, point at the original `id1`; Steam keeps it beside
the `rerelease` folder.

What the rerelease's `progs.dat` needs is ported from Ironwail:
- **Text.** Its `$` strings come from `localization/loc_<language>.txt`
  in `QuakeEX.kpf`, the zip beside its `id1`. The language is the
  `quake_language` console variable: `auto` follows the system, or set
  `english`, `french`, `german`, `italian` or `spanish`. Hexen II's own
  `language` variable is separate.
- **Builtins.** The extension builtins are in, with Ironwail's answers.
  There is no finale screen to wait for, no player settings, and monsters
  chase without the rerelease's path nodes.
- **Lights.** Quad Damage and the Pentagram light the player blue and
  red, as in Ironwail. That covers every entity in pure Quake and the
  players in the Quake player mode. Bits 16, 32 and 64 of any other Quake
  `progs.dat` are dropped, as Ironwail drops them, and Hexen II's own
  entities keep their meanings in every mode.
- **Not reachable.** The rerelease's progs uses `MOVETYPE_GIB` (gibs with
  their own gravity) and `EF_CANDLELIGHT` (a glow on Ogre grenades and
  Hell Knight spikes) only when `checkextension` reports
  `EX_MOVETYPE_GIB` or `EX_EXTENDED_EF`. Ironwail reports neither, and
  Hexenwail does the same, so they never come up. Gibs bounce as in the
  original, and the projectiles have no glow.

Nothing has to be typed for that layout, and a copied Hexen II folder
keeps finding Quake. The menu shows the `PAK0.PAK` it found. If Quake is
somewhere else, select the path line and type its `id1` folder or its
`PAK0.PAK` (Ctrl+V pastes). A path inside the Hexen II folder is saved
relative to it. Any other path is saved as typed, and a relative path
you set yourself is read from the Hexen II folder, not the current
directory. The setting is the `quake_path` console variable. It is
stored in `<userdir>/quakepath.cfg` and shared by every game and mod. On
Windows that file is in the Hexen II folder itself. `id1` is not listed
as a Hexen II mod, and neither is a copy of Quake's data under another
name (any folder whose `pak0.pak` holds Quake's `e1m1` and palette).
`game` and `-game` at launch refuse one too and say to point `quake_path`
at it (a dedicated server, which has no `quake_path`, says to give it
`-quakemaps` instead). A mod whose `gfx.wad` lacks a picture Hexen II needs (`tinyfont`,
say) cannot be switched to or started in either: the console says which
one is missing, and the game goes back to `data1`, or at launch stays in
the base game.

With `quake_path` unset and no `id1` in the Hexen II folder, Hexenwail
looks for Quake where a store installed it, the way Ironwail does: Steam
(on Linux and macOS under `~/.steam/steam`, `~/.local/share/Steam` or
their Flatpak copies; on Windows where the registry says), then GOG, then
the Epic Games Store (both Windows only). The original Quake from Steam
or GOG is tried before any 2021 rerelease (Steam's `rerelease` folder,
GOG's Quake Enhanced, Epic), and the first `PAK0.PAK` that is really
Quake's is used. The menu says which one it found, for example
"Found Quake (Steam)", and typing a path still overrides it. Only the
path is used: nothing is copied. `-steam`, `-gog` or `-epic` searches
only that store, and `-nosteam`, `-nogog` or `-noepic` (`-noegs`) skips
it. The dedicated servers do not search: they take the PAK
from `-quakemaps`.

When that search finds both an original and a rerelease, in one store or
in two, the Quake modes menu asks "Which Quake version would you like to
play?" the first time it opens, with **Remastered** and **Original** to
pick from. Remastered is the default. Esc goes back to Mods without
answering, and the menu asks again next time. The answer is kept as the
`quake_flavor` console variable (`remastered`, `original`, or empty for
not asked yet) in `quakepath.cfg`, beside `quake_path`. To change it
later, select **Version** under the modes; that row only appears when
both are found. Which `pak0.pak` is which comes from what it holds, so a
rerelease `id1` in the Hexen II folder counts as a rerelease. Until there
is an answer, the original is played, so a setup from before the
rerelease ran keeps what it found, and switching to a mode from the
console says on the console that the rerelease is installed too. Ironwail's
`-remastered` (or `-remaster`, `-prefremaster`) and `-original` (or
`-preforiginal`) pick one for that run instead. While one of them is
given, the menu does not ask and the Version row shows the choice but
cannot change it.

The two never share a folder, as in Ironwail, which keeps separate
settings folders for them. Played on the original, a mode keeps
`quake-pure` (and the rest) under the userdir, as before. Played on the
rerelease, it uses `.rerelease/quake-pure` under the userdir instead, so
saves, `config.cfg`, demos and screenshots stay apart. (On Windows that is
in the Hexen II folder.) Which one applies follows the `pak0.pak` that is
mounted, so a `quake_path` pointing at a rerelease `id1` uses the
`.rerelease` folder too. The leading dot keeps it out of the Mods menu.

This follows Ironwail's `ChooseQuakeFlavor` with these differences:
- **Where it asks.** Ironwail asks in a message box before anything
  starts, and only on Windows; elsewhere it plays the rerelease. A
  Hexenwail Quake mode is started from Mods > Quake, which has no message
  box, so the question is there, on every platform.
- **Kept.** Ironwail asks at every launch. Here the answer is kept, and
  Version changes it.
- **Folders.** Ironwail puts each flavour's settings in a folder of its
  own (`.original` and `.rerelease`). Here only the rerelease moves, per
  mode, and the original keeps the folders every mode already had, so
  nothing has to move.

Pick a mode to switch the whole game to it, the same way picking a mod
does. The game returns to the main menu. **New Game** starts that mode's
first map, and **Load** and **Save** use that mode's own save slots. Each
mode is a game directory of its own (`quake-pure`, `quake-cross`,
`quake-player` and `quake-maps` under the userdir), so modes never share saves or
`config.cfg` with each other or with Hexen II. To go back, open
**Mods > Hexen II**. This drops every Quake PAK and reloads Hexen II's
gamecode, palette, HUD and sounds.

| Mode | What you play | New Game starts |
|---|---|---|
| Quake | The Quake player against Quake's monsters, on Quake's maps (#997) | `start`, Quake's skill hub |
| Crossover | A Hexen II class against Quake's monsters (#998) | the class and difficulty menus, then `e1m1` |
| Reverse crossover | The Quake player against Hexen II's monsters, on Hexen II's maps (#1174) | Quake's skill menu (Easy, Normal, Hard, Nightmare), then `demo1`; no class menu |
| Quake maps | A Hexen II class against Hexen II's monsters on Quake's maps (#1175) | the class and difficulty menus, then `e1m1` |

**Quake** has Quake's own menus, as Ironwail draws them: the main menu
with the spinning Quake cursor, Single Player (New Game starts `start`,
where the hallways pick the skill), Load and Save with the mode's 12 save
slots, Options, Quake's help pages and its quit prompt, all in Quake's
art, font and menu sounds. The main menu has no Multiplayer, and adds
**Mods**, the way back to Hexen II and the other modes. Options has
Ironwail's sliders for Brightness, Contrast, Mouse Speed, Sound Volume
and Music Volume and an Invert Mouse checkbox, each changed with the
arrow keys or dragged with the mouse. It also lists Hexenwail's own
settings pages, which keep Hexen II's look. `cl_confirmquit 2` picks one
of Quake's classic quit messages. A click on **Yes** or **No** answers
the quit prompt, as it does Hexen II's. The console is in Quake's font
too. The other modes keep Hexen II's menus and console font. Quake and
Reverse crossover draw Quake's status bar, and the other modes draw
Hexen II's.

The browser build plays the Quake modes too. Import Quake's `id1`
folder with **Import mod folder**: the page stores it beside Hexen II's
data, where **Mods > Quake** finds it. `id1` is not offered as a mod of
its own.

The command-line switches below stay for scripts and tests. They choose a
mode for the whole session while the game directory stays `data1`,
except `-quakeplayer`, which plays in `quake-player` as the menu row does
(unless `-game` names another directory), so its New Game asks Quake's
skill and its saves stay apart.
Switching to a Quake mode in the menu replaces that mode, and switching
back to any other game directory restores it. `-game quake-cross` (or
another mode's directory) opens that mode's saves but mounts no Quake
archive. Pick the mode in **Mods > Quake** to mount it, or run
`game quake-cross` from the console. The dedicated servers have no
`quake_path`, so on them use the switches below.

### Command line

With registered Hexen II data, run
`hexenwail -quakemaps /path/to/ID1/PAK0.PAK +map e1m1`.
A path to `PAK0.PAK` mounts `PAK1.PAK` and later beside it too, as the
menu does. The engine reads the archive's `maps/*.bsp` files and automatically uses
its `gfx/palette.lmp` for their textures. Hexen II models, HUD and native
maps keep their own colors.

Without `-quakecross`, `-quakeprogs` or `-quakeplayer` this is the Quake
maps mode: the maps run with Hexen II's own gamecode, and you play one of
the four classes against Hexen II monsters, matched to Quake's by role.
Soldiers become archers, dogs small red spiders, knights scorpions, death
knights werejaguars, ogres archer lords, scrags fire imps, fiends
werepanthers, shamblers iron golems, zombies mummies, enforcers skull
wizards, vores skull wizard lords, spawn large yellow spiders, rotfish
hydras. The two bosses stay Quake's own, with Quake's models and sounds:
Chthon rises from the lava when the rune is taken and throws lava balls
at you, and as in Quake only the lightning between the electrodes hurts
him: one bolt at skill 0, three above. Shub-Niggurath (registered
`end.bsp`) dies to the teleporter's telefrag, and Quake's ending follows.
Weapons, ammunition, armor, health and powerups become class weapons,
mana, armor pieces and artifacts. Silver and gold keys open their doors
and runes go to the puzzle inventory. Doors, secrets, teleporters, exits
and saves work as in Quake. The start map's skill halls need the
mission pack (`-portals`); without it the skill stays as started, and
the episode 2 to 4 halls stay shut unless the PAK has those maps.

For experimental crossover play with a Hexen II class and its own weapons,
use `hexenwail -noportals -quakemaps /path/to/ID1/PAK0.PAK -quakecross +map e1m1`.
This runs soldiers, dogs, knights, fiends, ogres, scrags, zombies,
shamblers and Chthon from a trusted Quake 1.06 shareware PAK. As in Quake, only a
single hit of 60 or more gibs a zombie. A shambler's lightning is drawn
with Quake's bolt model. Chthon rises when the rune is taken, and the
electrodes' lightning brings him down as it does in Quake.
Pickups become class weapons, mana, armor and artifacts as above. Silver and gold
keys appear in the puzzle inventory as the Castle Key and Treasury Key,
respectively. Opening the matching door consumes the key. Quake's ambient
sounds play, dripping water included, and exploding boxes blow up with
Quake's splash damage, but the boxes are not drawn yet. Secret areas
count and announce themselves as they do in Quake. Teleporters behave
as in Quake: one that a trigger switches on stays off until then, so
monsters waiting behind it stay put. Doors, secret doors, buttons,
platforms, trains and triggers play the sounds their Quake `sounds` key
selects. Every sound comes from the game it belongs to, even where both
games have a file of the same name, such as `misc/secret.wav`: Quake's
doors, buttons, secrets, ambient sounds and monsters sound as they do in
Quake, and your Hexen II class and its weapons as they do in Hexen II.
That includes the impacts: an ogre's grenade explodes with Quake's
`weapons/r_exp3.wav`.
Load crossover
saves with the same gamecode, Quake PAK and crossover mode. This is
a combat preview, not full campaign support.

For the Quake player with native soldiers and dogs, use
`hexenwail -quakemaps /path/to/ID1/PAK0.PAK -quakeprogs +map e1m1`.
This experimental mode runs the archive's QuakeC gamecode on its maps,
so use a trusted Quake 1.06 shareware PAK. The status bar is Quake's,
drawn from the PAK's own `gfx.wad` with its palette and font: health,
armor, ammunition, weapons, keys, powerups, the face, the scoreboard
(hold Tab), and the level-complete and episode-end screens.
`viewsize 110` keeps only the bottom row and `viewsize 120` hides it.
The sounds are Quake's own, explosions, ricochets and spike hits
included, the screen tints for the quad damage,
pentagram, ring and biosuit are Quake's, and centered messages break
their lines as in Quake. The gamecode sees Quake's `registered`, not
Hexen II's: 1 only when the Quake archive holds the registered game's
`gfx/pop.lmp`, as in Quake. With the shareware PAK the start map's
registered-only gates stay shut and the end of episode 1 asks you to
register. Hexen II's own `registered` is not changed.
The network protocol is still Hexen II's. Loading a Hexen II map selects
its usual gamecode and its own status bar.

To play Hexen II's own maps as the Quake player, pick **Reverse
crossover** in **Mods > Quake**, or use
`hexenwail -quakemaps /path/to/ID1/PAK0.PAK -quakeplayer +map demo1`.
This experimental mode runs the Quake player, weapons, armor and damage
rules from the archive's gamecode against Hexen II's monsters, triggers
and puzzles. You start with the axe only. If a swing misses, it sweeps
downward for low monsters such as spiders without extending its reach.
Map pickups change as follows:

| Hexen II placement | What the Quake player finds |
|---|---|
| Second weapon (`wp_weapon2`) | Super shotgun |
| Third weapon (`wp_weapon3`) | Nailgun |
| Fourth weapon head / staff | Grenade launcher / rocket launcher, respectively. Each is a complete weapon; no assembly needed. |
| Blue / green / combined mana | Shells / nails / rockets, respectively. Large mana pickups give large ammo boxes. |
| Armor amulet, bracer or helmet | Green armor |
| Breastplate | Yellow armor |
| Instant health or Health Boost | Regular Quake health pickup, not a stored flask |
| Super Health Boost | Megahealth |
| Tome of Power / invincibility artifact / invisibility artifact | Quad Damage / Pentagram of Protection / Ring of Shadows |

Collectible puzzle pieces and keys (`puzzle_piece`) stay under Hexen II's
puzzle rules; they do not become Quake silver or gold keys. A
`puzzle_static_piece` displays a model when triggered; it is not another
pickup. This does not guarantee that every campaign gate works in this
experimental mode. The status bar is Quake's; the end-of-level screens stay
Hexen II's. Load saves with the same gamecode, Quake PAK and `-quakeplayer`
option.

The Quake player has no Hexen II class, so he collects the placements
meant for every class. Returning to a hub level puts him at the entrance
he came through, carrying his weapons and ammo; Quake's own rule drops
keys and powerups at each level change. Dying in single player restarts
the level as he entered it, as it does for a Hexen II class.

Some of Quake isn't there, by design. Hexen II's maps hold nothing that
becomes the plain shotgun, super nailgun, lightning gun or cells. Placed
torches, blast radius, mana boosts, teleport, summon, glyphs, haste,
polymorph and cubes of force are removed rather than stored for later use.
Pickups that Hexen II's code drops while you play (from broken pots, for
instance) stay Hexen II's. Hexen II experience and levels do nothing
for the Quake player. He crouches with Hexen II's crouch key, into a
Hexen II class's crouching size and speed, so he fits where they do:
Blackmarsh's Lens of Seeing is reached only through a fireplace you
crawl into (#1203). Hexen II's climbing onto barrels and other objects
isn't his; no level needs it to be finished.
Quake maps aren't affected by this option.

## External textures

Hexenwail supports external texture overrides — drop hi-res files into the game
directory to replace internal assets:

| Asset type | Override path | Cvar |
|------------|--------------|------|
| BSP textures | `textures/<name>.<ext>` | always on |
| BSP textures, one map only | `textures/<mapname>/<name>.<ext>` | always on |
| Sky, both layers | `textures/[<mapname>/]<sky>_solid.<ext>` and `<sky>_alpha.<ext>` | always on |
| Model skins | `models/<model>_<skin>.<ext>` | always on |
| Sprite frames | `models/<sprite>_<frame>.<ext>` | always on |
| Particles | `particles/<name>.<ext>` | always on |
| HUD/menu graphics | `gfx/<name>.<ext>` | `r_texture_external_hud 1` |
| Console font, menu font, console background | `gfx/menu/conchars`, `gfx/menu/bigfont2`, `gfx/menu/tinyfont`, `gfx/menu/conback` (`.<ext>`) | `r_texture_external_hud 1` |

`<ext>` is `dds`, `ktx`, `png`, `tga`, `jpg` or `pcx`. TGA may be any
type, including run-length encoded. Earlier builds skipped RLE TGAs,
so if a pack ships both `name.tga` (RLE) and `name.pcx`, the `.tga` now wins.
Sky layers, sprite frames and the 2D assets take only the decoded formats
(raw DDS, PNG, TGA, JPG, PCX). Raw DDS, PNG and JPEG images larger than 8192
pixels on a side (4096 in the browser), and TGA or PCX images larger than 4096,
are refused.

Each format is a separate file lookup. Without a pack installed this only
adds a few failed lookups per texture at load time; nothing changes on screen.

On Linux and other case-sensitive systems, file and directory names are
matched without regard to case, so `Textures/KEEP1/Rtex395.TGA` is found for
`textures/keep1/rtex395`.

### Loading textures on demand

Set `r_texture_streaming 1` before loading a map to defer wall, fence and
liquid textures until they come into view. The first draw of a model loads
its skins together. Sprites load replacements one frame at a time. Glow
and material maps load with the texture they belong to. Sky layers still
load with the map.

This saves loading time and video memory for areas you never visit. A large
texture can cause a pause when you first see it. Once loaded, it stays in
memory until the usual map or video reset. Use `r_texture_streaming 0`
(the default) and reload the map to load everything up front.

### Search order

The active mod takes priority over lower game directories, even across
formats. Within a game directory, the BSP texture `wall01` on `demo1`
is searched in this order:

1. `textures/demo1/wall01`
2. `textures/demo1/textures/wall01` (older jsHexen2 packs)
3. `textures/wall01`
4. `wall01`

For `models/`, `TextEff/`, `gfx/` and `particles/`, the direct path wins.
The same three `textures/` locations follow, keeping the full relative
name, for example `textures/demo1/textures/models/paladin_0.png`.

At each location the order is compressed DDS, compressed KTX, raw DDS,
PNG, TGA, JPG, PCX. An unsupported or unreadable image falls through to
the next format. Identical paths follow the usual loose-file and archive
search order.

### Texture names

Liquid textures are named `*lowlight` in the BSP, and `*` is not a legal
filename character on Windows, so write them with `#`: `textures/#lowlight.png`.

Fence textures (names beginning with `{`) are always treated as cutouts, so a
replacement works even if the file itself carries no alpha channel.

### Glow maps

A replaced texture loses the palette-index fullbright information the engine
normally derives its glow layer from, so ship the glow as a companion file:

```
textures/torch_side.png        albedo
textures/torch_side_glow.png   the bits that stay lit
```

`_luma` is accepted as a synonym for `_glow`, so packs built for FTE or
DarkPlaces work unmodified. Model skins use the same convention
(`models/mummy_0_glow.png`). Without a companion file a replaced texture simply
has no glow layer — `gl_fullbrights 0` disables the whole feature.

### Wall and model material maps

Use `_norm` for a normal map or `_bump` for a grayscale height map. If both
exist, `_norm` wins. Add `_gloss` to control highlights.

For metallic/roughness materials, put `textures/wall01_orm.png` beside
`textures/wall01.png`, or `models/armor_orm.png` beside a model skin.
Pack three grayscale masks into the RGB channels of one image:

| Channel | Black | White |
| --- | --- | --- |
| Red: ambient occlusion | Occluded | Unoccluded |
| Green: roughness | Smooth, sharp highlights | Rough, broad highlights |
| Blue: metallic | Nonmetal | Metal, highlights tinted by the base colour |

If you have no occlusion map, fill red with white. `_orm` replaces `_gloss`
when both exist. `r_gloss_intensity` scales highlights for either format;
`r_gloss_exponent` applies only to `_gloss`. Walls still use baked lighting.
Relief and highlights take their light direction from the map's deluxemap,
if it has one (see [Deluxemaps](#deluxemaps-light-direction-for-normal-maps)),
or from a fixed direction if it does not.

For MDL, use the skin name (`models/mummy_0_norm.png`), even if you keep
the original skin. For MD3 and MD5, put the maps beside the skin image:
`models/armor.png` takes `models/armor_norm.png` and `models/armor_gloss.png`.
If an MD3 uses the model filename instead of its shader name to find the
skin, use that filename for the maps too.

`r_materialmaps 0` disables the effect and skips loading the maps. If it
was off when the model loaded, enable it and reload the map.

### Parallax on walls (offset and relief mapping)

A wall's height map can give it real depth: mortar sinks between the
bricks and shifts behind them as you move. The height is the alpha
channel of the `_norm` map, white at the surface and black at the deepest,
which is the DarkPlaces and FTEQW convention. A `_bump` map's grey already
is a height, so it works with no extra step.

It is off by default, so walls look as they always have:

```
r_offsetmapping 1          // 0 off, 1 offset, 2 relief
r_offsetmapping_scale 0.04 // depth, in repeats of the texture
```

or **Options > Display > Advanced Graphics > Parallax**.

- **Offset** (`1`) is cheap: three extra reads per pixel. It shifts the
  texture by its depth, which reads well head-on and softens at
  grazing angles.
- **Relief** (`2`) marches down the view ray and finds where it meets the
  height: 15 reads per pixel on desktop, 9 on WebGL2 and the GLES build.
  Edges stay sharp at grazing angles, and a deep groove hides what is
  behind its rim.
- The depth is a fraction of one repeat of the texture, as in FTEQW and
  DarkPlaces, so a pack tuned for either looks the same here. A negative
  value turns the height map inside out.
- A `_norm` with no alpha channel, or none at all, has no height, and the
  texture stays where it was.
- Walls and brush entities only, under baked lighting and `r_rtworld 1`
  alike. Models, water and sky are not offset. The lightmap is not either,
  so shadows stay on the wall's face.
- `r_materialmaps 0` turns it off along with the other maps. On a map with
  no material maps it costs nothing.
- Desktop GL, the GLES/WebGL2 tier and `-gpu` all draw it. The software
  renderer does not.

### Sky chrome on models (`_reflect`)

A model can reflect the map's skybox, like polished metal or glass. Mark
where with a `_reflect` mask, DarkPlaces' name for it, beside the skin the
way `_gloss` sits: `models/gauntlet_0_reflect.png` for skin 0 of
`gauntlet.mdl`, or `models/armor_reflect.png` beside an MD3 or MD5 skin.
Each texel's colour is how much of the sky that texel reflects, in that
tint: black reflects nothing, white the full sky.

It is off by default, so models look as they always have:

```
r_skychrome 1         // 0 off; 1 full strength, up to 4
```

or **Options > Display > Advanced Graphics > Sky Chrome**.

- The sky is the skybox the map or the `sky` command loaded, turning with
  it under `r_skybox_speed`. A map with Hexen II's scrolling sky, or `sky ""`, has no
  skybox, so models reflect a dim grey-blue sky instead: still shiny,
  never a wrong picture.
- The reflection is added to the skin before lighting, so a chrome model in
  shadow stays dark and a lit one brightens.
- A `misc_modelpimp` with spawnflag 128 chromes a model that has no mask (see
  [docs/MODELPIMP.md](docs/MODELPIMP.md)). The mask then comes from the
  skin's `_gloss` map if it has one, or covers the whole skin.
- On a model that also takes jsHexen2's `r_chrome`, the sky chrome wins.
- The mask loads with the other material maps, so `r_materialmaps 0` skips
  it; reload the map after turning that back on. `r_skychrome` itself takes
  effect at once.
- Desktop GL, the GLES/WebGL2 tier and `-gpu` all draw it. The software
  renderer does not.

### Sky layers and sprite frames

The classic scrolling sky has two layers: a solid one behind and a masked one
in front. Replace them together as `<sky>_solid` and `<sky>_alpha`, where
`<sky>` is the BSP's sky texture name (`sky000`, `sky001`, ...). The `_alpha`
file needs an alpha channel. Each layer is looked up in the per-map directory
first, then in `textures/`, so a map can override one layer and take the other
from the shared pool. If either layer is missing, the map keeps its own sky.

Sprite frames are named after the `.spr` file without its extension, plus the
frame number: `models/bspark_0.tga` for the first frame of `models/bspark.spr`.
A frame inside an animated group is numbered `group * 100 + index`. Only the
texture changes, so the frame keeps the size and origin it has in the `.spr`.

### jsHexen2 texture packs

Packs made for jsHexen2, such as jeank's Hexen II retexture, load without
renaming. They ship a whole game folder, `Hexen II/DATA1/`. Copy only these
five folders from `DATA1` into your `data1` folder:

| From the pack | What it is |
|---------------|------------|
| `Textures/` | world textures, per-map folders, sky layers |
| `Models/` | model skins and sprite frames |
| `gfx/` | menu art, class portraits, console and menu fonts |
| `Maps/` | coloured lighting (`.lit`) for the retail maps; each one matches its retail map |
| `TextEff/` | effect maps: caustics, detail texture, crosshairs, blood screen, shiny and rusty surfaces, chrome models and water reflections (see below) |

On Linux, if `data1` already has a folder with the same name in different
case (`textures` next to the pack's `Textures`, say), put the pack's files
into the existing folder rather than beside it. Only one of two folders that
differ only in case is searched.

The pack's `Portals/Maps/` folder holds the coloured lighting for the Portal
of Praevus maps; copy it into your `portals` folder. The Portal of Praevus
textures are in `DATA1/Textures` with the rest.

Do **not** copy the pack's `pak0.pak`, `pak1.pak`, `PROGS.DAT`, `config.cfg`,
`AUTOEXEC.CFG` or `jsHexen2.exe`. They would replace your own game data and
settings.

#### Effect maps (`TextEff/`)

The pack's `TextEff/` folder holds the art for jsHexen2's own effects. Copy
it into your `data1` folder as well, and Hexenwail uses these sets:

| Files | Effect | Default |
|-------|--------|---------|
| `caust00` to `caust31` | Underwater caustics, animated at 16 frames a second, in place of the built-in pattern | **on** when the files are there |
| `detail` | A fine grain tiled over walls and floors, close up | off |
| `cross00` to `cross17` | Image crosshairs | off |
| `blood00` to `blood07` | A blood splatter over the screen when you take damage | off |
| `Shiny`, `Shiny2`, `Shiny3` | A reflection over metal, glass, marble and polished stone | off |
| `rustmetal`, `rustmetal2`, `crackstone` to `crackstone3`, `scratchglass2` | Rust, cracks and scratches over those same surfaces | off |
| `Shinymodel`, `Shinymodel2` | Chrome on monsters, weapons, pickups, statues and furniture | off |
| `Shinywater` | Animated highlights on liquid surfaces | off |

The table lists the v38 files. Custom sets can use slots 0–99 for `cross`,
0–31 for `blood` and 0–63 for `caust`. Missing or unreadable slots are
skipped. `cross1` wins over `cross01`; numbering in the console starts at
zero and counts only loaded images. For example, if only `cross2` and
`cross5` load, choose them with `crosshair_image 0` and `crosshair_image 1`.

Without the folder, nothing changes: the caustics are the built-in
procedural ones, the crosshair is the built-in one, and there is no detail
texture or blood screen. The images are not part of Hexenwail; they come
only from the pack.

By default caustics show only underwater, aligned across the world and
models. `r_caustics_surface 1` instead puts each pack frame on wetted
walls and floors, once per base tile, visible from above and below where
the map and water opacity allow. With no frames or `r_caustics_texture 0`,
the built-in underwater pattern returns. `r_caustics 0` disables both.

The other three change how the game looks, so they are off until you turn
them on:

```
r_detail 1            // detail texture on walls and floors
crosshair 1           // a crosshair at all, then pick an image:
crosshair_image 3     // TextEff/cross03; -1 is the built-in crosshair
r_bloodscreen 1       // blood screen on damage
```

| Cvar | Default | jsHexen2 name | What it does |
|------|---------|---------------|--------------|
| `r_caustics_texture` | 1 | `gl_caustictexture` | 1: pack at 16 fps. 2: one loop per second. 0: built-in pattern |
| `r_caustics_surface` | 0 | — | 1: project pack frames onto wet faces instead of following the camera underwater |
| `r_caustics_intensity` | 0.35 | `gl_causticalpha` | Strength of the caustics, either kind |
| `r_detail` | 0 | `gl_detailtexture` | 1: grain sized by texture pixels. 2: repeats per base tile, skipping wet faces, glass and metal (including rusted metal) |
| `r_detail_scale` | 8 | `gl_detailscale` | Repeats per 256 texture pixels in mode 1; per tile in mode 2 (whole numbers from 1 to 64) |
| `r_detail_alpha` | 0.5 | `gl_detailalpha` | Strength of the detail grain, 0 to 1 |
| `crosshair_image` | -1 | `crosshairtype` | Which `crossNN` image to draw; -1 for the built-in crosshair. Needs `crosshair` set to 1 or 2 |
| `crosshair_image_pixels` | empty | `crosshairsize` | Square in screen pixels, clamped to 16–64. `reset crosshairsize` restores native scaling |
| `crosshair_image_size` | 1 | — | Multiplier of the image's own size, before `scr_crosshairscale` |
| `crosshair_image_alpha` | 1 | `crosshairalpha` | Opacity of the crosshair image |
| `r_bloodscreen` | 0 | `bloodscr` | 0: off. 1: health damage. 2: jsHexen2-style, including armour hits |
| `r_bloodscreen_time` | 1 | `bloodscrtime` | Seconds the splatter takes to fade |
| `r_bloodscreen_alpha` | 1 | `bloodscralpha` | Opacity of the splatter after the heaviest hits |

Use individual names from the table, not a foreign config. Hexenwail
saves its own names. The modes differ as follows:

- **Blood screen, mode 1.** Each hit that takes health picks one of the splatters at
  random and shows it at full strength. The splatter then fades out over
  `r_bloodscreen_time` seconds. A hit of 20 health or more shows at
  `r_bloodscreen_alpha`, and smaller hits show fainter, down to about half
  of it. Damage that only your armour takes draws no blood. A new hit while the
  splatter is still more than half visible keeps the same image, so steady
  damage (lava, a lightning stream) builds up one splatter instead of
  flickering between them.
- **Blood screen, mode 2.** Every hit picks again, even if armour absorbs it.
  The image covers just the 3D view and fades as frames are drawn, even
  while paused. Try `bloodscrtime 4` and `bloodscralpha 0.9`.
- **Caustics.** The pack's frames darken and brighten the surface around
  its own colour, so the floor keeps its overall brightness and the light
  pattern carries the effect. (The built-in pattern only brightens, as it
  always has.)
- **Detail texture.** The image is a grey grain around mid-grey, and it
  darkens or brightens the wall around its own colour, so the overall
  brightness stays about the same. With `r_detail 1`, a replacement
  four times as large makes the grain four times finer; divide
  `r_detail_scale` by four to match. With `r_detail 2`, the grain stays
  the same size when you replace the wall texture.
- **Crosshair image.** `crosshairsize 48` draws even a non-square image in a
  48-pixel square. The native mode keeps the image's aspect ratio.

Blood screen mode 1 runs on the game clock, so a
splatter on screen when you pause stays there, unfaded, until you unpause.
When you skip through a demo, splatters follow the demo's clock, so one can
appear already partly faded, or not at all.

`r_texteff` in the console lists what loaded, and prints
`No detail texture loaded` when `detail` is missing. The images are loaded
whenever they are present, whatever the settings say, so turning an effect
on takes effect at once. The full v38 set uses about 4 MB of video memory.

All of these effects work with the OpenGL renderer, the GLES/WebGL2 build and
`-gpu`. The 8-bit software renderer in the browser draws none of them.

#### Projected shadows and transparency

In GL and GLES/WebGL2, `r_shadows 1` keeps the classic flat shadow.
`r_shadows 2` follows the floor under the model, blends animation poses
and fades as the model rises, disappearing at 128 units. A single plane
cannot wrap around a stair edge. Both modes use `gl_shadowalpha` (0–1,
default 0.5), `gl_shadowstencil` (default 1 where available, 0 lets
overlapping shadows darken each other) and `r_noshadow_list`. Put the
mode in `autoexec.cfg` to keep it; 0 is off. These are projected MDL
shadows, not the shadows cast by individual light sources.

`r_brush_alpha`, `r_model_alpha` and `r_fx_alpha` set opacity separately
for translucent non-liquid brushes, translucent alias models and translucent
sprites. Use 0–1, or reset to −1 for `r_wateralpha` on GL and the original
palette blending on web software. Software draws partial overrides with
a 4×4 dot pattern. Explicit entity alpha takes priority over whole-model opacity.
On GL, `r_model_alpha` also controls odd palette indices in translucent
model skins, including Force Cube beams. Zero stays a hole and nonzero
even indices stay opaque. This changes opacity, not glow.

Set `gl_spritealpha 90` for jsHexen2's indexed sprite opacity (0–255,
−1 restores native rendering). It affects embedded frames, not replacement
images. Sprites flagged transparent by the model use 127 instead. An
explicit `r_fx_alpha` still wins for translucent sprites, and entity alpha
wins over both.

`r_force_liquid_transparency 1` (jsHexen2: `gl_force_liguid_transparency`,
spelled that way) lets normally opaque world liquids follow `r_wateralpha`
only where the map shows both sides of the surface. With brush blending
enabled, opacity runs from 40% to 100%; `r_brush_alpha 0` uses the water
value directly. Positive `r_lavaalpha` and `r_slimealpha` still take
priority. Set the force switch to `0` (default) to restore normal liquids.

#### Water reflections

Set `r_water_reflection 1` (jsHexen2: `gl_water_reflection 1`) to use
`TextEff/Shinywater.jpg` on water, slime and lava. As in
[jeank's jsHexen2 1.21.01](https://hexen2retex.narod.ru/), the highlights
shift with your viewpoint and drift even when you stand still. They come
from the image, not a mirror view of nearby scenery. The effect is off by
default and does nothing if the image is missing.

#### Planar water reflections

`r_water_planar` mirrors the room in still water, the way jsHexen2 does.
It is off by default. Turn it on in **Options > Display > Advanced
Graphics > Planar Water**, or from the console:

| Value | Reflection |
|---|---|
| `0` | Off (default) |
| `1` | Half resolution, walls and floors only |
| `2` | Half resolution, with monsters, items and you |
| `3` | Full resolution, with monsters, items and you |

Each frame reflects one water surface: the level one below you that takes
up most of the view. Water at other heights looks as it always did. Lava,
slime, teleporters and water on moving brushes are never mirrored. The
reflection is faint when you look straight down and grows toward the
horizon, the way real water behaves. It ripples with the surface's warp,
`gl_waterwarp_amount`.

`r_wateralpha` still decides how much shows through translucent water.
The reflection takes the place of part of what is under the surface, and
opaque liquids stay opaque. On the surface it reflects, the mirror view
replaces `r_water_reflection`'s Shinywater highlights.

The reflection draws the scene a second time, so it costs frame rate.
Lower the setting if it does. It works on desktop GL, GLES/WebGL2 and
`-gpu`. The 8-bit software renderer has no reflections.

#### Water refraction

`r_water_refract 1` makes clear water bend what is under it. With Planar
Water on, the floor of a pool, the steps going down into it and anything
swimming there ripple with the surface, as in FTEQW (`r_waterstyle 2` and
`3`) and DarkPlaces (`r_water`). It is off by default, so water looks as it
always did. Turn it on in **Options > Display > Advanced Graphics >
Refraction**, or from the console:

```
r_water_planar 2           // refraction needs Planar Water on
r_water_refract 1
r_water_refractdistort 0.01   // how far it ripples, a fraction of the screen
```

It applies to the same surface Planar Water reflects, and only where that
water is see-through. `r_wateralpha` still decides how much of the floor
shows, so at the stock 0.33 the water stays as murky as it was, just
rippling. Opaque liquids stay opaque: the Castle gold pool (`*rtex346`),
lava and slime never refract, and nor does any water you have made opaque
with `r_wateralpha 1`. The ripple follows `gl_waterwarp_amount`; set it to
`0` or `r_water_refractdistort 0` for a still image. Above the waterline
nothing is bent, so a pillar standing in a pool keeps its straight edge.

Under the stock resolutions (Planar Water `1` and `2`) the view under the
water is drawn at half resolution, and is a little softer than without
refraction; `3` draws it at full resolution. Particles under the water, such
as bubbles, are not drawn through it. It draws the scene once more, so it
costs frame rate, a little less than the reflection itself. It works on desktop
GL, GLES/WebGL2 and `-gpu`; the 8-bit software renderer has none.

#### Shiny surfaces, rust and chrome

jsHexen2 makes some walls and floors shine, puts rust, cracks or scratches
over them, and makes some models look like polished metal. Hexenwail does
the same with the pack's maps. All three change how the game looks, so they
are off until you turn them on:

```
r_shiny 1             // reflections on metal, glass, marble and stone
r_rusty 1             // rust, cracks and scratches over them
r_chrome 1            // chrome on models
```

Which surfaces and models take an effect is decided by name, the way
jsHexen2 does it. The lists, maps and maths below were read from
`jsHexen2.exe`.

| Surface class | Textures (any case; each is a name prefix) | Reflection map, strength, scale | Overlay |
|---|---|---|---|
| Glass | `rtex199`, `rtex018`, `rtex083`, `rtex467` | `Shiny`, glass | `scratchglass` (`rtex018`), `scratchglass2` (`rtex083`, `rtex467`), glass scale |
| Metal | `rtex105`, `eviltex`, `rtex386`, `rtex201` | `Shiny2` (else `Shiny3`), metal | none |
| Rusted metal | `rtex099` `rtex054` `rtex120` `rtex121` `rtex011` `rtex012` `rtex072` `rtex104`; `rtex073` `rtex075` `rtex094` `rtex096` `rtex102` `rtex103` `rtex100` `rtex119` `ttex247` | `Shiny2` (else `Shiny3`), rusted | `rustmetal` (first group) or `rustmetal2` (second), metal scale |
| Shiny, no overlay | animated `+0air` `+0fire` `+0steam` `+0tria` `+0wat` and their `+a` twins, `mtex481` `mtex482` `rtex015` `rtex047` `rtex085` `rtex518` | `Shiny3` (else `Shiny2`), plain | none |
| Cracked stone | `ttex376`, `ttex386` to `ttex392`; `marble` `rpal316` to `rpal320` `rtex010` `rtex074` `rtex095` `rtex097` `rtex122` | `Shiny3` (else `Shiny2`), cracked | `crackstone` (first group) or `crackstone2` (second), plain scale |
| Stone | `celtbrown` `marbleseam` `mtex510` `rpal239` `rpal281` `rpal282` `rpal314` `rpal315` `rtex123` `rtex126` `rtex129` `rtex130` `rtex131` `rtex348` `rtex466` `rtex513` `rtex514` `rtex520` `thronetex1` | `Shiny3` (else `Shiny2`), plain | `crackstone3` (else `crackstone2`, `crackstone`), plain scale |

`marbleseam` is listed under Stone but shines as Cracked stone: jsHexen2
compares `marble` first, and it matches the start of `marbleseam`. Sky and
liquid (`*`) textures never shine, and neither does a translucent surface.

- **Reflection.** The map slides across the surface as you move: its
  coordinate is jsHexen2's, the reflection of your view in the face,
  `r_shiny_distance` setting how far it moves. It multiplies the lit wall
  by twice its own colour times the strength, so bright parts of the map
  brighten the wall and dark parts darken it.
- **Overlay.** The rust, crack or scratch image is laid over the wall's own
  texture by its alpha channel, repeating once per repeat of the wall
  texture times its scale. Hexenwail deliberately lights these marks with
  the wall. They stay visible in bright areas but fade into shadow instead
  of looking self-lit in a dark room, as jsHexen2's unlit overlays can.

| Cvar | Default | jsHexen2 name | What it does |
|------|---------|---------------|--------------|
| `r_shiny` | 0 | `gl_shinytexture` | Reflections on the surfaces above |
| `r_shiny_distance` | 0.5 | `gl_shinydistancefactor` | How far the reflection moves with your view; 0 holds it still |
| `r_shiny_normalize` | 1 | `gl_shinynormalize` | 1: normalize the reflection vector, as jsHexen2 does by default |
| `r_shiny_alpha`, `r_shiny_scale` | 0.6, 2 | `gl_shinyalpha`, `gl_shinyscale` | Strength and repeats of the plain (Shiny and Stone) reflection |
| `r_shiny_cracked_alpha`, `r_shiny_cracked_scale` | 0.5, 1 | `gl_shinycrackedalpha`, `gl_shinycrackedscale` | The same, cracked stone |
| `r_shiny_metal_alpha`, `r_shiny_metal_scale` | 0.9, 6 | `gl_shinymetalalpha`, `gl_shinymetalscale` | The same, metal |
| `r_shiny_rusted_alpha`, `r_shiny_rusted_scale` | 0.6, 4 | `gl_shinymetalrustedalpha`, `gl_shinymetalrustedscale` | The same, rusted metal |
| `r_shiny_glass_alpha`, `r_shiny_glass_scale` | 0.6, 8 | `gl_shinyglassalpha`, `gl_shinyglassscale` | The same, glass |
| `r_rusty` | 0 | `gl_rustytexture` | Rust, crack and scratch overlays |
| `r_rusty_scale` | 0.5 | `gl_rustyscale` | Overlay repeats on cracked stone and stone, 0.1 to 16 |
| `r_rusty_metal_scale` | 1 | `gl_rustymetalscale` | The same, rusted metal |
| `r_rusty_glass_scale` | 0.5 | `gl_rustyglassscale` | The same, glass |

A strength below 0.1 counts as 0.1, as in jsHexen2; turn the effect off
with `r_shiny 0` instead.

**Chrome.** jsHexen2 sorts models into sixteen categories by file name and
gives each a strength (one of six) and a scale (its own):

| Category | Models | Strength cvar (default 0.8) | Scale cvar, default |
|---|---|---|---|
| Power-ups | `models/a_*`, `models/i_*` (the rest) | `r_chrome_power` (`gl_power_chrome`) | `r_chrome_scale_powerup` (`gl_powerup_chromescale`), 1.4 |
| Puzzle pieces | `models/puzzle/*` | `r_chrome_power` | `r_chrome_scale_puzzle` (`gl_pazzles_chromescale`), 0.5 |
| Weapon pickups | `models/w_*` | `r_chrome_weapon` (`gl_weapon_chrome`) | `r_chrome_scale_weapon` (`gl_weapon_chromescale`), 8 |
| Health | `a_hboost`, `i_hboost` | `r_chrome_bonus` (`gl_bonus_chrome`) | `r_chrome_scale_health` (`gl_health_chromescale`), 0.12 |
| Blue, green, combined mana | `i_bmana`, `i_gmana`, `i_btmana` | `r_chrome_bonus` | `r_chrome_scale_blumana`, `_grnmana`, `_redmana` (`gl_*mana_chromescale`), 1 |
| (bonus) | none in Raven's data | `r_chrome_bonus` | `r_chrome_scale_bonus` (`gl_bonus_chromescale`), 0.1 |
| Monsters | archer, imp, necromancer | `r_chrome_monster` (`gl_monster_chrome`) | `r_chrome_scale_monster` (`gl_monster_chromescale`), 0.2 |
| Toxic monsters | spider, scorpion | `r_chrome_monster` | `r_chrome_scale_monstertoxic` (`gl_monstertoxic_chromescale`), 0.1 |
| Shined monsters | golems | `r_chrome_monster` | `r_chrome_scale_monstershined` (`gl_monstershined_chromescale`), 0.2 |
| Water monsters | fish, hydra, medusa | `r_chrome_monster` | `r_chrome_scale_monsterwater` (`gl_monsterwater_chromescale`), 0.1 |
| Statues | `anglstat` `athena` `king` `lion` `mars` `neptune` `samurai` | `r_chrome_interior` (`gl_interior_chrome`) | `r_chrome_scale_statue` (`gl_statue_chromescale`), 0.3 |
| Bells, crosses, gem lights | `bellring`, `cross*`, `gemlight` | `r_chrome_interior` | `r_chrome_scale_arcyellow` (`gl_arcyellow_chromescale`), 0.2 |
| Furniture | `bench` `burner` `candle` `castrch` `cauldron` `cflmtrch` `chest1` `cube` `fountain` `lantern` `pot*` `rflmtrch` `snow*` | `r_chrome_interior` | `r_chrome_scale_interior` (`gl_interior_chromescale`), 0.1 |
| Your weapon (player hands) | the weapons you hold, but not the Paladin's gauntlets or the Necromancer's spell book | `r_chrome_player` (`gl_player_chrome`) | `r_chrome_scale_playerwpn` (`gl_playerwpn_chromescale`), 0.2 |

`r_chrome` (`gl_alias_chrome`) switches all of it, default 0. A strength of
0 turns its categories off. Health, green mana and the toxic and water
monsters use `Shinymodel2`, the others `Shinymodel`; the toxic and water
monsters' chrome drifts slowly. The name matching is jsHexen2's, quirks
included: the Assassin's crossbow starts with `models/cross`, so it is
chromed as a cross (interior), and the snow leopard as furniture.

The chrome multiplies the lit model by twice the map's colour times the
strength, with jsHexen2's coordinates from the model's normals and your
view. It does not affect the model's glowing (fullbright) parts or its
opacity. Translucent models keep their chrome with ordinary blending
(`r_oit 0`, the default) and with either order-independent transparency
mode (`r_oit 1` or `2`). On desktop, affine model mapping warps the chrome
along with the skin, even on translucent models. `r_softemu 3` turns this
warp on unless you set `r_softemu_mdl_warp 0`. Set `r_softemu_mdl_warp 1`
to use it with any software-look setting.

The effects cost some speed while they are on. A chromed model leaves the
batched (instanced) model path, and its chrome coordinates are worked out
for every vertex on the CPU. On one test machine at 1280x720, a frame took
about 17% (Mission Pack `monsters` map) to 22% (`village1`) longer with
`r_chrome 1`, and about 32% longer with all three on.

With `r_shiny`, `r_rusty` and `r_chrome` at 0, or without the maps, the
game draws exactly as before, with the same shader programs it always used:
the effects live in separate shader variants that are only selected while
an effect is on, and the renderer skips every per-texture and per-model
effect step. `r_texteff` lists how many of the twelve maps loaded.

The menu art and fonts need `r_texture_external_hud 1`. World textures, skies,
skins and sprites load as soon as the files are there. To check that a file
was picked up, set `developer 1` and load a map: every replacement prints a
line such as `IMG: "rtex008" replaced by textures/rtex008.tga (256x256)`.

Setting `r_texture_external_hud` while the game is running swaps the console
font, the menu font and the console background straight away. Other menu and
HUD pictures already on screen keep the version they were loaded with until
the next map, `game` change or `vid_restart`.

Font images (`conchars`, `tinyfont`, `bigfont2`) and the sky's `_alpha` layer
need an alpha channel: an RGBA DDS, a 32-bit TGA, or a PNG with an alpha
channel or a `tRNS` transparent colour. Without one,
black is drawn as black rather than see-through, so a JPEG or 24-bit TGA
font shows solid cells. jsHexen2 does the same, and the retexture pack ships
all of these as 32-bit TGA.

### Compressed textures (DDS/KTX)

A 2048×2048 RGBA texture is about 21 MB of VRAM once mipped; the same art as
BC1 is under 3 MB, and BC3 under 6 MB. For a pack spanning a whole episode that
is the difference between running and not.

Supported: DDS with `DXT1`/`DXT3`/`DXT5`, `ATI1`/`BC4U`, `ATI2`/`BC5U`, or a
DX10 header carrying BC1–BC5 or BC7; and KTX 1.1 holding any of the same
formats. Cube maps, volume textures, arrays and uncompressed KTX are skipped.

Mip levels in the file are used as-is, so include a full chain. `gl_picmip`
and the GPU's maximum texture size are honoured by starting further down that
chain, which is why a container that ships a single oversized level is skipped
rather than uploaded: block data cannot be rescaled the way an RGBA image can.

Which families are available depends on the driver; the console prints what it
found at startup (`Compressed textures: S3TC yes, RGTC yes, BPTC yes`). S3TC is
an extension rather than core GL, and the ES/WebGL2 build has neither RGTC nor
BPTC.

Legacy 2D DDS files with 24-bit RGB or 32-bit RGB(A) pixels are decoded
like PNGs, using the channel masks and row pitch. Only the top image is
used; the engine builds any needed mipmaps.

2D assets — HUD, menu graphics and the particle sprite — deliberately do not
take a compressed source. They are uploaded unmipped at their native size,
which is exactly the case block compression damages most.

## Realtime light files

On desktop GL and GLES/WebGL2, put `maps/<map>.rtlights` beside the map
and run `r_editlights_reload` to pick up changes without restarting the
level. `r_editlights_reload bsp` uses only the map's own lights;
`r_editlights_reload none` removes point lights but keeps the sun and
minimum light. Loading a map restores automatic file selection.
`r_rtworld 1` uses the selected lights instead of the map's baked point
lights. The sun, minimum light and brush shadow casters still come from
the map. `r_rtlights_list` shows the imported lights by file line.

Use one DarkPlaces/FTE light per line: `x y z radius [red green blue style]`.
For example, `!64 32 96 300 1 0.5 0.2 0` casts warm light without shadows.
The renderer uses linear falloff, with reach capped at 4096 units. Extended
rows also supply corona intensity, corona size and the realtime mode bit.
Append `fov=60` after the mode bits for a 60-degree spotlight. Pitch
points down for positive angles, yaw turns left, and roll has no effect
on a circular cone. Omit `fov` or use `fov=0` for a point light.
Fade options can follow the style, the three angles or the mode bits.
`fademin=512 fademax=1024` keeps the light and its corona at full
strength up to 512 units from the camera, then fades both linearly to
zero at 1024. Omit `fademax` or set it to zero to disable distance fading.
Cubemap projection, animated rotation and material scales are not applied.
Missing, empty or wholly malformed files leave map lights intact.
For malformed rows the console reports the first bad line and the number
skipped. Valid lights in the same file still load.

## Light coronas

`r_coronas 1` adds soft, coloured halos to dynamic lights such as fireballs.
With `r_rtworld 1`, torches, flames, candles, lanterns, gems and globes on
the map get halos too. The halos follow the light's colour and flicker.
They replace `gl_flashblend` bubbles, not the separate `gl_glows` model
effects. The software renderer does not draw them.

```
r_coronas 0             // off by default; 0.5 for half brightness, 1 for full
r_coronas_intensity 1   // brightness multiplier
r_coronas_mindist 128   // hide lights closer than this many world units
r_coronas_fadedist 256  // fade up to full brightness over the next 256 units
r_coronas_occlusion 1   // 0 lets halos show through walls
```

With occlusion on, a halo dims as its source passes behind a wall or an
opaque model. On `-gpu` with multisampling, or when depth is unavailable,
only the map blocks the halo. `r_coronas_info` reports which method was
used and how many lights were submitted, including any hidden by depth.

For mappers: plain `light` entities have no halo unless you set `_corona`
to a positive brightness or set the `2` flag in `pflags`. The `1` flag
disables realtime shadows for that light; use `3` for a halo without
shadows. An explicit `_corona 0`
turns a map light's halo off. `_coronasize` sets the radius as a fraction
of the light's reach (default `0.25`).

## Coloured map lighting: `.lit` files and BSPX lumps

A map's coloured lighting can come from two places:

- a `.lit` file beside the map (`maps/demo1.lit` for `maps/demo1.bsp`), from
  the same game folder as the map or one searched before it;
- an `RGBLIGHTING` lump inside the map itself, which `light -bspx` or
  `light -bspxlit` from ericw-tools writes. Lumps like this are called
  BSPX lumps. They sit after the map's normal data, so an engine that does
  not know them still loads the map.

If both are there, the `.lit` file wins, as it does in FTEQW. That lets you
replace a map's lighting without recompiling the map. A `.lit` or lump of the
wrong size for the map is ignored, and the console says so.

If neither source supplies usable colour, Hexenwail also reads a packed
`LIGHTING_E5BGR9` BSPX lump. It converts the samples to 8-bit lightmaps
at map load: 1.0 becomes 128 and values above 255 clip. This lets maps
with only packed lighting work, but does not preserve HDR highlights.

`gl_coloredlight` picks what is drawn:

| `gl_coloredlight` | With a `.lit` or BSPX lighting |
|---|---|
| `0` | white light from the map. A map compiled with `light -novanilla` has no white light, so it is made from the coloured light: each spot takes its brightest colour channel, which is what the compiler writes as white light. |
| `1` (default) | the coloured light as it is |
| `2` | the coloured light, brightened where it is dimmer than the map's white light |

The 8-bit software renderer in the web build draws white light only. On a
`-novanilla` map it makes the white light the same way.

`tools/bspx_tool.py` lists a map's BSPX lumps. It can also put a `.lit` file
into a map (`add-lit MAP.bsp MAP.lit OUT.bsp`) or remove the white lighting,
as `-novanilla` would.

### Lightmap scale: `LMSHIFT` and `DECOUPLED_LM`

A vanilla map has one lightmap sample (a luxel) every 16 texture units. A
compiler can write finer or coarser lightmaps in BSPX lumps:

- `LMSHIFT`, with `LMOFFSET` and `LMSTYLE`: a luxel every 2, 4, 8, 32 ...
  texture units, chosen per face. ericw-tools' `light -lmscale` and the
  `_lmscale` key on a brush entity write these.
- `DECOUPLED_LM`: each face gets its own lightmap axes, a set number of
  world units apart, whatever the texture's scale or rotation. ericw-tools
  2.0's `-world_units_per_luxel` writes this. If a map has both, this one wins.

The OpenGL, GLES and `-gpu` renderers draw these lightmaps. They are used for
the static light, the light on models, dynamic lights and the light probes.
The rules follow FTEQW; Ironwail does not read these lumps.

Most compilers also write the normal 16-unit lightmap. The engine falls back
to that one for any face whose BSPX lightmap it cannot use, for example a
face more than 255 luxels across, or a lump of the wrong size, which the
console reports. The 8-bit software renderer and the server read `LMOFFSET`
and `LMSTYLE` or `LMSTYLE16` on the normal 16-unit grid. For other scales
or `DECOUPLED_LM` they use the original face lightmap, if present. A
`-novanilla` map without that fallback leaves those faces unlit.

`developer 1` prints how many faces used each kind when a map loads.
`tools/bspx_light.py` writes these lumps into a map for testing.

### Deluxemaps: light direction for normal maps

A lightmap stores how much light reaches a wall, but not where it comes from.
So on a map without one, normal and gloss maps (see
[Wall and model material maps](#wall-and-model-material-maps)) are lit from a
fixed direction. A deluxemap adds the direction for each luxel. With one,
bumps are lit on the side that faces the lamp, and highlights sit where the
lamp would put them.

ericw-tools `light -lux` writes a deluxemap beside the map, and
`light -bspxlux` writes it into the map. The engine looks for these, in this
order, and uses the first one that fits:

1. `maps/NAME.lux`
2. `luxs/NAME.lux`
3. `maps/NAME.dlit` (the DarkPlaces name)
4. the BSPX `LIGHTINGDIR` lump inside the map

A deluxemap must be exactly as long as the map's lighting. One that is not,
for example a `.lux` left over from an older compile of the map, is skipped,
and the console says so. A `.lux` from a lower-priority game directory than
the map is ignored, as a `.lit` is.

```
r_deluxemapping 1   // 0 lights normal maps from the fixed direction
```

- Each luxel uses one direction: the brightest light's, roughly. Styles are
  blended by how bright each one is, so a flickering light does not move the
  direction while it flickers.
- It has no effect on a map without normal or gloss maps. On a map without a
  deluxemap it costs nothing, and walls look as they did before.
- It needs the lightmap atlas (`gl_lmatlas 1`, the default). Translucent
  walls and water keep the fixed direction. Under `r_rtworld 1` every light
  already has its own direction, so the deluxemap is not used.
- The OpenGL, GLES/WebGL2 and `-gpu` renderers use it. The software renderer
  has no normal maps.
- The rules follow FTEQW. Ironwail does not read deluxemaps.
  `tools/bspx_light.py --lux` (or `--luxfile`) writes one into a test map.

## Scripted particles (`r_particledesc`)

`r_particledesc` replaces selected built-in effects with FTEQW `r_part`
scripts or a DarkPlaces `effectinfo.txt`. The default is empty: all
effects stay built in. Name up to eight configs, separated by spaces
or commas. Ordinary names load `particles/<name>.cfg` from the game
directory or a pak. `effectinfo` or `effectinfo.txt` loads
`effectinfo.txt` from the **root** of the game directory or pak:

```
r_particledesc hexenwail-demo
r_particledesc effectinfo
r_particledesc "effectinfo hexenwail-demo"
r_particledesc "mysmoke myblood"
r_particledesc ""                 // back to the built-in effects
```

`classic` and `none` are skipped, as in FTEQW. A later config
overrides an earlier one, effect by effect. An effect no config
names stays built in, so a config can replace just the explosion.
Configs reload when the cvar changes, when you switch game
directory, and on `r_partreload`. `r_partlist` lists the loaded
effects with their live particle counts. The scripted particles
have their own pool of 32768, apart from the built-in ones.

A small original example ships as
[`docs/particles/hexenwail-demo.cfg`](docs/particles/hexenwail-demo.cfg).
It replaces the explosion, the red blood spray, the rocket trail and
the blood trail. Copy it to `<userdir>/data1/particles/` (on Linux,
`~/.hexen2/data1/particles/`). You can also copy FTEQW's
`h2part.cfg` there and set `r_particledesc h2part`. Its particle
bursts, trails and rain work without the optional
`particles/fteparticlefont.tga` atlas. Its `ce_` model and sprite
effects are not particle replacements here and stay built in.

To compare effects without hunting for monsters, use `testeffect`.
Like `testparticles`, it works only in single player at skill 2 or
under.
`testeffect explosion` sets one off 128 units ahead. The kinds are
`explosion`, `tarexplosion`, `lavasplash`, `teleport`, `blood` (the
red flesh puff, `pe4_2`) and `gunshot` (`te_gunshot`, then `pe_0`). `testeffect trail 0`
draws a rocket trail across the view, and any `rt_` number from 0 to
19 works. An optional last number sets the distance. Each command
calls the same function the game does, so it shows whichever version
is live.

### Effect names

Names are case-insensitive in both formats. These are the names
Hexenwail looks up:

| Built-in effect | Config name |
|---|---|
| `R_RunParticleEffect` (bullet puffs, sparks) | `pe_<colour>`, then `pe_default` tinted with the colour; the rocket explosion sentinel uses `te_explosion` |
| `R_RunParticleEffect2`/`3`/`4` | `pe2_<type>_<colour>`, then `pe2_<type>` tinted (likewise `pe3_`, `pe4_`); `<type>` is the particle type number, so `pe4_2` is the fast-falling blood |
| `R_ParticleExplosion` | `te_explosion` |
| `R_ParticleExplosion2` | `te_explosion2_<colour>`, then `te_explosion2` tinted |
| `R_BlobExplosion` | `te_tarexplosion` |
| `R_LavaSplash` | `te_lavasplash` |
| `R_TeleportSplash` | `te_teleport` |
| `R_ColoredParticleExplosion` | `te_coloredexplosion_<colour>`, then `te_coloredexplosion` tinted |
| Rain | `te_rain_<colour>`, then `te_rain` tinted |
| Snow | `te_snow` |
| Spike, gunshot and wizard hits | `te_spike`, `te_superspike`, `te_gunshot`, `te_wizspike`, `te_knightspike` (then the `pe_` names above) |
| HexenWorld hits | `te_gunshot`, `te_blood`, `te_lightningblood` |
| Trails, `rt_` 0 to 19 in order | `tr_rocket`, `tr_grenade`, `tr_blood`, `tr_wizspike`, `tr_slightblood`, `tr_knightspike`, `tr_vorespike`, `tr_fireball`, `tr_ice`, `tr_spit`, `tr_spell`, `tr_vorpmissile`, `tr_setstaff`, `tr_magicmissile`, `tr_boneshard`, `tr_scarab`, `tr_acidball`, `tr_bloodshot`, `tr_grensmoke`, `tr_purify` |

`te_explosion2`, `te_coloredexplosion`, `te_snow`, `tr_grensmoke` and
`tr_purify` are Hexenwail's names; FTEQW's config has no effect for
them. A "tinted" fallback draws its first block in that palette
colour. Colours past 255 are Hexen II's translucent ones and draw at
half alpha. Extra layers and `assoc` effects keep their own colours.

### DarkPlaces `effectinfo.txt`

For example, save this as `<userdir>/data1/effectinfo.txt`, set
`r_particledesc effectinfo` and try `testeffect explosion`:

```
effect TE_EXPLOSION
type static
count 48
size 4 8
color 0x00CCFF 0xFFFFFF
alpha 256 256 128
velocityjitter 80 80 80

effect TE_EXPLOSION
type alphastatic
countabsolute 1
size 16 16
sizeincrease 32
color 0x0077FF 0x0077FF
alpha 160 160 160
```

Each `effect NAME` starts a layer, ending at the next `effect` or
end of file. Repeating a name in the same file adds another layer,
even after other effects. A later config replaces the whole group.
There are no braces. Supported directives:

- `count` multiplies the incoming count; `countabsolute` adds a fixed
  amount. `trailspacing` is the distance between trail particles.
  `underwater` and `notunderwater` select layers by the contents at the
  spawn point or trail start (water, slime and lava count as submerged).
- `type` accepts `alphastatic`, `static`, `smoke`, `spark`, `bubble`,
  `blood`, `beam`, `snow` and `entityparticle`. `blend` accepts
  `alpha`, `add` and `invmod`; `orientation` accepts `billboard`,
  `spark` and `beam`. Beams span the two ends of a trail.
- `color` picks between two `0xRRGGBB` colours. `alpha min max fade`
  uses 256 for opaque and fades by `fade` units per second.
  `time min max` sets lifetime in seconds; without it the fade sets
  the lifetime, or 15 seconds if there is no fade.
- `size min max`, `sizeincrease`, `stretchfactor`, `rotate` (start
  angle range and speed range, in degrees), `originoffset`, `originjitter`,
  `velocityoffset`, `velocityjitter`, `velocitymultiplier`, `airfriction`
  and `gravity` (1 is 800 units per second squared).
- `tex first end` picks a sprite starting at `first`, stopping before
  `end`; equal numbers select a single sprite. The default is cell 63
  on the 8-by-8 `particles/particlefont` atlas; cell 60 uses
  `particles/nexbeam`. `particles/particlefont.txt` can override cells
  0–255 with `index image` or `index s1 t1 s2 t2 [image]`, using
  normalised coordinates. Keep random runs evenly spaced on one atlas.
  Missing images use generated sprites.

This is a particle reader, not a DarkPlaces gamecode interface. Only
the names in the table above have game hooks. Lights, stains, decals,
oriented surfaces, bounce, liquid friction and relative offsets are
unsupported. Snow draws as ordinary particles.

### FTEQW `r_part` keywords

One statement per line, or several separated by `;`. `//` and
`/* */` comments work. Keywords are case-sensitive and effect names
are not. Lines that are not `r_part` blocks are skipped, as are the
console commands FTEQW configs carry. `r_part +name` adds a block to
`name`; naming an effect again replaces it, along with its `+` blocks.

Supported, with FTEQW's meaning:

- **Texture:** `texture`, `nearest_texture`, `tcoords`, `atlas`.
  Give a game-relative path such as `particles/glow.tga`. Images
  load as PNG, TGA, JPG or PCX, not compressed DDS or KTX.
  If an image is missing, the effect gets a built-in
  sprite instead: a soft ball when the texture name contains `ball`
  or `glow` (and for `texturedspark`), a fuzzy puff otherwise.
- **Spawning:** `count`, `step`, `spawnchance`, `spawnmode` (`box`,
  `circle`, `ball`, `spiral`, `tracer`, `telebox`, `lavasplash`,
  `uniformcircle`, `distball`; `syncfield` spawns as `box`),
  `spawnorg`, `spawnvel`, `orgadd`, `orgbias`, `orgwrand`, `assoc`,
  `underwater`, `notunderwater`.
- **Motion:** `veladd`, `randomvel`, `velbias`, `velwrand`,
  `gravity`, `friction`, `rotation`, `rotationstart`, `rotationspeed`.
- **Life and size:** `die`, `scale`, `scalerand`, `scalefactor`,
  `scaledelta`, `stretchfactor`, `alpha`, `alpharand`, `alphadelta`.
- **Colour:** `rgb`, `rgbf`, `red`/`green`/`blue`, `rgbdelta`,
  `rgbdeltaf`, the per-channel `*delta`, `rgbdeltatime`, `rgbrand`,
  `rgbrandf`, the per-channel `*rand`, `rgbrandsync` and its
  per-channel forms, `colorindex`, `colorrand`, `citracer`,
  `rampmode` (`none`, `nearest`/`absolute`, `lerp`, `delta`),
  `ramp`, `rampindex`, `rampindexlist`.
- **Look:** `type` (`normal`, `spark`/`linespark`,
  `sparkfan`/`trianglefan`, `texturedspark`, `beam`/`vbeam`),
  `blend` (`blendalpha`, `add`/`adda`, `addc`, `blendcolour`,
  `subtract`, `invmoda`, `invmodc`, `premul_blend`, `premul_add`,
  `premul_subtract`; `rtsmoke` draws as `premul_blend`),
  `beamtexstep`, `beamtexspeed`.

Recognised but ignored. They are counted in the load message, and
`developer 1` names each:
dynamic lights (`light*`), `model`, `sound`, `emit` and the other
`emit*` keywords, `bounce` and the `clip*` keywords, stains,
`inwater`, `if`, `shader`, `spawntime`,
`viewspace`, `perframe`, `averageout`, `nostate`, `up`, and the
`areaspread`/`offsetspread` aliases. Decals (`type decal`,
`cdecal`, `udecal`) load but are not drawn. Hexenwail's own decals
are `r_decals`.

### Limits for both formats

512 effect blocks, 64 layers per chain, 16 ramp entries per block,
64 texture variants, 32768 live particles. A beam joins the particles
of one spawn, and a trail starts fresh each frame. Inside the
order-independent transparency
pass (`r_oit 1`), every blend mode draws as ordinary alpha blending.
The 8bpp software renderer draws each particle as the nearest palette
colour, translucent below alpha 0.6 or when additive, and skips
`invmod` effects.

## Moving settings from jsHexen2

Start with a clean Hexenwail config. Copy individual settings you want,
not a third-party startup script. In the console, `find crosshair` searches
commands and variables. Enter a variable's name alone to see its value.
Try changes in a running level and put non-saved choices in your own
`autoexec.cfg`. The pack tables above list the accepted effect aliases.

| Older name | Try instead |
|---|---|
| `list` | `cmdlist`, `cvarlist`, `aliaslist` or `find` |
| `gl_texels`, `gl_aniso_level` | `imagelist` for textures; `gl_texture_anisotropy` for filtering |
| `r_texture_external` | `r_external_textures` for the world and models, `r_texture_external_hud` for 2D art |
| `show_fps`, `gl_fpslimit`, `gl_vsync` | `showfps`, `host_maxfps 72` (a rate, not a switch), `vid_vsync` |
| `gl_screen_width`, `gl_screen_height`, `vid_describemode` | `vid_width`, `vid_height`, `vid_describemodes`, `vid_describecurrentmode` |
| `r_menusize` | `scr_menuscale`, `scr_conscale` and `scr_sbarscale` size different parts of the screen |
| `fmod_*`, `midi_*` | `music`, `music_stop`, `music_pause`, `music_resume`, `music_loop`, `bgmvolume`, `midi_volume`; file paths and loop settings can differ |

These are alternatives, not aliases. Old 3dfx `vid_switch` and FMOD driver
restart commands have no equivalent.

### Controls

First launch, switching games and **Options → Reset to Defaults** start from
the same keyboard, mouse and gamepad controls, continuous mouse look, Full
HUD and All Codecs music with MIDI volume linked to music volume. Mods can
override these defaults. Saved preferences apply on startup, including
`freelook 0`. Reset clears custom bindings (including double taps) and
restores the defaults without changing your name, colour, class, screen
mode or device selections.

- `cl_keylayout modern` (default) adds WASD + mouselook, Space jump,
  Shift run/walk, Mouse1 attack and the wheel on top of the shipped
  `default.cfg`. `classic` keeps the game's shipped key bindings instead.
  Options → Game → **Key Layout** switches it; **Options → Reset to Defaults**
  or `defaultcontrols modern` / `defaultcontrols classic` applies the chosen
  layout to the current keys.

- `cl_alwaysrun 1` makes `+speed` **walk** while held. With 0 it runs while
  held. Unlike jsHexen2, holding the speed key isn't always a request to run.
- Use `freelook 1` for continuous mouse look, or `freelook 0` and
  `bind MOUSE2 +mlook` for hold-to-look. `lookspring 1` recentres on
  release when free look is off. `lookstrafe 1` turns horizontal mouse
  motion into strafing while looking. `+klook` uses forward/back for pitch.
- To diagnose missing mouse clicks, leave `in_debugkeys 0` and set
  `in_debugmouse 1`. Each press and release shows the SDL button number,
  binding name (right is `MOUSE2`, middle is `MOUSE3`), input destination
  and capture state. The trace says whether SDL input reached `Key_Event`
  or why it was withheld. Share just those lines. `in_debugmouse 0` stops the
  trace. The broader `in_debugkeys 1` also logs typed text.
- `cl_minpitch -70` and `cl_maxpitch 80` are the normal limits.
  `m_fullangles 1` allows ±90° on keyboard, mouse, stick, gyro and touch;
  0 restores your limits. `m_accel 1` adds mouse speed times `m_accelscale`
  to sensitivity before zoom scaling. Acceleration is off by default.
- SDL-mapped pads still use `GP_*` (e.g. `bind GP_A +jump`). `joystick 1`
  also opens the first **unmapped** SDL stick, including on hotplug.
  `joystick 0` (default) releases it; `-nojoy` disables both. Keep a keyboard
  binding such as `bind SPACE +jump` alongside `bind JOY1 +jump`.
- Buttons 1–4 are `JOY1`–`JOY4`; 5–32 use the same number after `AUX`.
  If there's a hat, its up/right/down/left take `AUX29`–`AUX32` instead.
  Use `in_debugkeys 1` to identify buttons, `joyadvancedupdate` to read axes.
- With `joyadvanced 0`, X turns (strafes with `+strafe`), Y moves forward/back
  or pitches while looking. Set `joyadvanced 1` to assign the first six axes
  with `joyadvaxisx`, `joyadvaxisy`, `joyadvaxisz`, `joyadvaxisr`, `joyadvaxisu`
  and `joyadvaxisv`: 0 off, 1 forward, 2 pitch (`+mlook` or `freelook 1`),
  3 strafe, 4 turn. Use 18/20 for relative pitch/turn reports. For example,
  `joyadvaxisx 4; joyadvaxisy 1; joyadvaxisr 3; joysidesensitivity 1`.
- `joyforwardthreshold`, `joypitchthreshold`, `joysidethreshold` and
  `joyyawthreshold` ignore travel up to 0.15 by default (1 = full travel).
  Replace `threshold` with `sensitivity` for signed gain (respectively
  −1, 1, −1, −1). Changes apply immediately and are saved.
- `joy_flick 1` turns the right stick into a flick stick, as in Ironwail.
  Push it past `joy_flick_deadzone` (0.9) and the view turns to face that
  direction over `joy_flick_time` seconds (0.125). While the stick is held
  out, rotating it turns the view by the same angle. Rotations of less than
  `joy_flick_noise_thresh` degrees per frame (2) are damped.
  `joy_flick_adjust_speed` (30) is how quickly that rotation is applied, per
  second; 0 applies it at once. `joy_flick_recenter` (0.0) is the share of
  your pitch that each flick levels out, from 0 to 1. These two have meant
  this since #1269. Before that, adjust speed was a multiplier with a default
  of 1, so an older config may still hold `joy_flick_adjust_speed "1.0"`.
  Under the new meaning that makes turning crawl; fix it with
  `joy_flick_adjust_speed 30`.
- `cl_sidespeed` and `cl_backspeed` do nothing here. Raven fixed Hexen II's
  strafe speed at 225 and backpedal speed at 200, and changing them would
  change how the game plays, so a Quake habit like `cl_sidespeed 350` prints
  a notice instead. Use `cl_movespeedkey` with `+speed` or `cl_alwaysrun`
  to change speed.

### Picture and HUD

Open **Options → Display → Advanced Graphics** on GL, GLES/WebGL2 or
SDL_GPU. Type an effect name in Display or on that page to search. Use
Left/Right or the D-pad to cycle Crosshair Image through Off, both built-in
sights and the loaded images. The preview follows Image Size (Native or
16–64 pixels) and Image Opacity; oversized art shrinks to fit. Without
`TextEff/cross` images only the built-ins are available. The page also
controls blood, detail, bloom, caustics, reflections, rust, shine and chrome.
Fog density changes the current map only; projected shadows last for the
session. **Progs** changes gameplay, not rendering.

In the web software renderer, enable **Options → Game → Crosshair**, then
choose **Options → Display → Misc → Crosshair Scale**. Auto keeps the
original size. Use `crosshair 1` for the plus or `crosshair 2` for dots;
`scr_crosshairscale 2` doubles either sight without enlarging the HUD.

For a still sky, set both `r_skyspeed_back 0` and `r_skyspeed_front 0`.
The classic sky scrolls at 8 and 16 texels per second by default. Negative
speeds reverse a layer. Use `r_fastsky 1` to replace the clouds with a
solid colour, or `r_fastsky 0` to show both layers again.

**Options → Display → Rendering → Liquid Warp** sets the strength of ripples
on water, slime and lava, including in the web software renderer. Choose
**Off** for flat textures or set `gl_waterwarp_speed 0` to freeze the ripples.
The slider goes up to 200%. In the console, `gl_waterwarp_amount` and
`gl_waterwarp_speed` both range from `0` to `4` and default to `0.5`.
**Water Warp** (`r_waterwarp`) controls the separate underwater screen effect.

**Water Tint** cycles through Classic, Blue, Green and Clear (`r_watercolor`
0–3). To reduce damage flashes without changing the underwater tint, try
`gl_cshiftpercent_damage 25`. Set it to `0` to remove the flash or `100`
to restore it. These settings also work in the web software renderer.

`gl_cshiftpercent 50` halves the combined tint without changing the
individual strengths. Set it to `100` for full strength. To switch tints
off temporarily, use `gl_polyblend 0`; `gl_polyblend 1` restores them.

In GL, set `gl_menu_linear` for fonts and `gl_hud_linear` for HUD and menu
pictures (including large number graphics). Use `0` for sharp pixels or `1`
for smoothing. Defaults: `gl_menu_linear -1` keeps only the big menu font
smooth; `gl_hud_linear 0` keeps pictures sharp. Both apply immediately,
including to replacement art, independently of `gl_texturemode`.

Set `scr_sbaralpha` for the full bar, `scr_minialpha` for the mini HUD
(`viewsize 120`) and `scr_inventoryalpha` for the inventory strip. Each
runs from `0` (hidden) to `1` (solid, default). At low resolutions try
`scr_sbarscale 1` and sharp fonts. Software rendering keeps `sbtrans`.

**Options → Display → HUD Layout** cycles Full (`viewsize 110`), Mini
(`120`), Off (`130`) and Clean (`140`). A fresh install starts on Full.
Raven's `default.cfg` sets `viewsize 100`, which ends the view above a
strip of background under the status bar, so the engine follows it with
`viewsize 110`, as Ironwail does. Reset to Defaults also replaces `viewsize 100`
from loose `data1` or `portals` defaults, including when a mod inherits them.
A mod's own `default.cfg` and your saved `config.cfg` still win at startup.
After a mod's shipped `autoexec.cfg` runs, your saved bindings and archived
settings from `config.cfg` are applied again, so the mod's startup graphics
overrides do not erase a chosen display preset on every launch.
With `cfg_enginedefaults 0`, Reset Defaults keeps
Raven's value. `viewsize 100` and below still work from the console.

Set `r_decals 1` to leave impact marks, blood and scorch marks on nearby
solid walls, floors and ceilings. The last 128 marks fade out over 30
seconds. Changing maps or setting `r_decals 0` (the default) clears them.
Available in GL, GLES/WebGL2 and `-gpu`, not the software renderer.

To stop map lights flickering, set `r_flatlightstyles 1` for their average
brightness or `2` for their brightest frame. Set it back to `0` to resume
animation. By default, `r_lerplightstyles 1` smooths transitions between
frames. Use `r_lerplightstyles 0` for the classic stepped effect.

If models look black on a dark floor beside a lit wall, try `r_lightprobes 1`.
Models pick up some of the colour of nearby walls and ceilings. This leaves
the weapon in your hand and the light level monsters see unchanged. The
default `0` keeps floor-only sampling. GL, GLES/WebGL2 and `-gpu` only.

**Local fog for mappers.** Make a static brush entity named `trigger_fog`
and set `_fog` to `0.4 0.2 0.3 0.5` for blue mist (density, then RGB from
0 to 1). No gamecode change is needed. The whole view takes on that fog
when the camera enters the brush, not when the player's feet touch it.
Leaving restores the current map or server fog. A density of `0` makes a
clear pocket; the last matching entity in the BSP wins where brushes overlap.
`r_vfog 0` disables these areas. The air and liquid overrides below take
precedence. GL, GLES/WebGL2 and `-gpu` only.

| jsHexen2 setting or effect | Hexenwail choice |
|---|---|
| Pickup and missile lights | `r_dlight_profiles 1` enables jsHexen2's 16 light profiles on live pickups, artifacts, missiles and light sources (default `0`). Requires `r_dynamic 1` and `gl_extra_dynamic_lights 1`. `gl_coloredlight 0` makes them white; `gl_torch_dlight 0` disables torch lights. Profiles replace automatic lights, not mapper overrides. `r_dlight_model_list` still adds native torch lights. |
| Map and liquid fog | `gl_fogenable 1` adds linear fog in air (`gl_fogstart 800`, `gl_fogend 3000`, in map units). Colours follow the map name; unknown maps and `gl_fogautocolor 0` use `gl_fogred`, `gl_foggreen`, `gl_fogblue` (0–1). Separately, `gl_underwaterfog 1` fades from 5 units to `gl_waterfogdistance` (1400); set `gl_waterfogred`, `gl_waterfoggreen`, `gl_waterfogblue` for colour. Replace `water` with `lava` or `slime` for their own colours and distances (400 and 500). Both switches default to 0, restoring map or server fog and any `fog` command changes. Contents tints remain. GL, GLES/WebGL2 and `-gpu` only. |
| Hardware gamma | `r_js_display 1` selects the jsHexen2 display profile. Use `gl_gamma_level` for the old gamma value (e.g. `1.25`), `gl_contrast_level` (both 0.5–2, neutral 1) and `gl_overbright_level` (10–40, neutral 10). This affects the final image, not lightmap `gl_overbright`. `r_js_display 0` (default) restores native `gamma`, `contrast`, `r_bloom` and `r_waterwarp` settings. |
| Bloom and underwater distortion | In that profile, `gl_bloom 1` adds glow before the HUD. Try `gl_bloom_diamond_size 8` (4/6/8), `gl_bloom_alpha 0.24`, `gl_bloom_intensity 1.1`, `gl_bloom_darken 3`, `gl_bloom_sample_size 256` and `gl_bloom_fast_sample 0`. `waterscreendeform 2` stretches the projection in water, slime and lava (0–5). Set `gl_bloom` or `waterscreendeform` to 0 to disable each separately. |
| Caustics and grain | `r_caustics_surface 1` projects pack frames onto wet faces. `r_caustics_texture 2` matches the one-second loop. `r_detail 2` repeats the grain per tile on eligible dry surfaces. |
| Ice and other trails | Enable each separately (all default to `0`): `r_particle_adv 1` turns ice into snow, `r_particle_jstrails 1` uses jsHexen2 trail spacing, and `r_particle_jsradius 1` starts rider and gravity-well particles at 0–255 units instead of 300–555. With `gl_particles 1`, `r_particle_jsatlas 1` uses the softer jsHexen2-style dots, snow and rain instead of the native or replacement sprite. Square and software particles keep their own shapes. |
| `envmap` | In a map, `envmap` writes or replaces `env0.rgb` through `env5.rgb` in the current game's user directory. Each file is **raw 256×256 RGBA8**, bottom row first, without a header, HUD or weapon. Face order: +X, +Y, −X, −Y, +Z, −Z (yaw 0 for both poles). This is an offline capture, not reflections. |
| Pose and lighting smoothing | With `r_lerpmodels 1` (also `r_lerp_viewmodel 1` for weapons), `r_lerp_fixed 1` blends single poses over 0.05 seconds without changing grouped animations. `r_lerp_muzzle 1` snaps the firing pose and the next pose. Independently, `r_lerp_model_light 1` softens lighting changes as models move and turn. All three options default to `0`; none changes network interpolation. Models from the Quake PAK follow `r_lerpmodels_quake` instead of `r_lerpmodels` ("Smooth Quake" in the Game menu). It defaults to `1` and blends over the whole pose interval, as Ironwail does, because Quake animates at half Hexen II's rate. |

### Game text and sound

**Options → Game → Text Language** (`language 1`) selects Russian game
text on the next map or save load. Supply `gfx/language/strings.txt` and
a matching legacy 8-bit font. An absent or incompatible main table resets
the choice to English (`language 0`). `infolist.txt` and `puzzles.txt`
in that directory fall back separately. This doesn't translate the menus
or enable Unicode input.

In **Options → Sound**, set **Sample Rate** (`snd_mixspeed`, the counterpart
of `s_samplerate`) and restart the game. The default is 44100 Hz. `-mixspeed`
overrides `-sndspeed`, which overrides the saved rate for that launch only.
Use `soundinfo` to see the active rate, audio driver, buffer size, MIDI
player, SoundFont path and available music formats. **MIDI Volume** (`midi_volume`, 0–100%)
follows `bgmvolume` by default (`-1`, or step left past 0%). Launch with
`+midi_volume -1` to restore that link over a saved independent level.
`volume` controls sound effects and is limited to 0–1.
Use **Music Pack** (`bgmtype mp3`) and ripped files instead of Windows
MCI CD playback on SDL3. Put `trackNN.ogg` or `trackNN.mp3` in
`music/hexen2/` or `music/portal/`. `music/menu.ogg` or `music/menu.mp3`
can play at startup, not on every visit to the menu. See
[Music](docs/README.music) for track selection and mute settings.
If SDL reports an unavailable audio driver, remove any forced
`SDL_AUDIODRIVER` value. For a silent run use `SDL_AUDIODRIVER=dummy`.

## AI upscale tool

Use `tools/upscale-pak.sh` to extract and upscale all assets from a PAK file (requires nix):

```bash
# Base game
./tools/upscale-pak.sh ~/hexen2/data1/pak0.pak ~/hexen2/data1

# Full game (palette from pak0)
./tools/upscale-pak.sh ~/hexen2/data1/pak1.pak ~/hexen2/data1 --palette ~/hexen2/data1/pak0.pak

# Portal of Praevus
./tools/upscale-pak.sh ~/hexen2/portals/pak3.pak ~/hexen2/portals --palette ~/hexen2/data1/pak0.pak
```

Options: `--scale 2|3|4` (default 4), `--upscaler realcugan|realesrgan` (default realcugan), `--denoise -1|0|1|2|3`.

## Game data paths

**Flatpak:** Drop your game data into `~/.var/app/io.github.hexenwail.hexenwail/.hexen2/`

To launch a mod with portals data included: `hexenwail -mod <modname>`

### Switching games from the console

`game` on its own prints what is mounted, bottom to top, the way Ironwail
does: `"game" is "data1;portals;mymod"`. `game <dir>` switches to a mod,
and `game data1` goes back to the base game. Several directories stack in
the order given, with the last one on top, so `game base addon` puts
`addon` over `base`. A directory written as `-name` is a mission pack and
goes first: `game mymod -portals` runs `mymod` over Portal of Praevus.
`portals` always goes first, however it is named. Each directory may be in
the Hexen II folder or the userdir. A name with `/`, `\`, `..` or `:` is
refused, and so is a missing directory, before anything is unloaded.

Older configs that say `game mymod 1` keep working: a number after the
first directory is the old portals flag. `1` adds `portals` under the mod
when Portal of Praevus is installed, and `0` adds nothing. Every switch
puts `max_edicts` back to its default, so one mod's limit does not carry
into the next. A Quake mode's directory (`quake-cross` and the others) is
a whole game and cannot be stacked with another.

**jsHexen2 1.21.01 saves.** Direct loading still rejects these 64-light-style
saves. With the game closed, use Python 3 from the source tree to import
a trusted slot into a **new** directory beside your Hexenwail saves:

```sh
python3 tools/import_jshexen2.py --progs /path/to/share/hexenwail/portals/progs.dat \
    /path/to/old/s0 /path/to/userdir/portals/imported
```

Give it the whole slot (`info.dat` and every map's `.gip`) and the exact
`progs.dat` you'll use to play. The example uses bundled Portal of Praevus
gamecode: start with `-portals`, then enter `load imported` in the console.
Use matching maps and gamecode throughout the hub. If a saved field or
function is missing, choose compatible [gamecode](#bundled-gamecode)
rather than deleting the field. The original and existing slots are left
alone. For multiplayer, start with the same number of client slots.

For **jsHexen2 1.21 protocol 19** demos or servers, launch with
`hexenwail -jsprotocol19 +playdemo name` or `hexenwail -jsprotocol19 +connect h2://address`.
To host, use `h2ded -jsprotocol19 +map demo1` or start a listen server with
the same switch. All peers must use the same dialect. The switch selects
protocol 19 for hosting unless you specify another number. Only 19 changes:
float angles and server interpolation deadlines replace Raven's framing.
Restart without the switch for Raven 19 (`sv_protocol 19` alone). There is
no automatic detection. Protocols 18, 20, 21, 100 and HexenWorld are unaffected.

## Multiplayer

The multiplayer menu and the ordinary `connect` command automatically try the
Hexen II protocol first, then try HexenWorld when the Hexen II endpoint does not
answer or accepts the control request but sends no H2 signon data. Use
`h2://address` or `hw://address` to force a protocol when needed; this fallback
is bounded and an H2 rejection is not silently retried as HW.

A vanilla HexenWorld install needs the retail `data1/pak0.pak` and
`pak1.pak`, plus `hw/pak4.pak` from the [Hammer of Thyrion HexenWorld game
data](https://uhexen2.sourceforge.net/download.html). HexenWorld servers
advertise their game directory during signon. Hexenwail mounts `hw/` as the
shared HW layer and puts the advertised mod above it, so Siege is still
HexenWorld protocol rather than a third protocol.

For HexenWorld co-op, start `hwsv` with `+deathmatch 0 +coop 1 +map demo1`.
Exits carry players to the next map without Hexen II's hub saves.
With `+deathmatch 0`, **whether or not co-op is enabled**, a campaign map
such as Barbican (`demo2`) can exceed HexenWorld's limit of 255 sounds.
The server keeps the first 255, warns once per map and continues without
the extra sounds. Use `+developer 1` before `+map` to list the omissions.
Deathmatch still treats a sound overflow as a map error.

Siege is **not** contained entirely in `pak4.pak`. The upstream
`hexenworld mods/siege.tgz` archive installs a `siege/` directory containing,
at minimum, `hwprogs.dat`, the Siege maps (including `maps/siege.bsp`),
models, sounds, menu graphics, and MIDI data. Keep that directory beside
`hw/`; the server's advertised `siege` gamedir must be present on the client.
The server can reference other maps or assets, so install the complete Siege
archive rather than copying only `siege.bsp`. The client reports the missing
path and leaves signon if a required world/model is unavailable instead of
remaining behind the loading screen.

When reporting a connection problem, include the console lines for `server set
the gamedir`, `signon complete`, and any `HexenWorld missing` message. A
successful join prints `signon complete`, followed by the first rendered world.

## Bundled gamecode

Releases ship compiled gamecode (`progs.dat`, `progs2.dat`) beside the engine —
in `gamecode/` next to `hexenwail.exe` on Windows, in `share/hexenwail/` next to
`bin/` on Linux — so the gamecode fixes apply without copying anything into your
game directory.

It is used **only** when the progs the engine is about to load is the base
game's own *and* you are actually playing the base game. A mod that ships its
own `progs.dat` always wins, and so does a mod that ships none: in that case the
game keeps the retail gamecode it would have used anyway. Mods are never
affected.

**Options → Game → Gamecode from** picks the source, and takes effect on the
next new game (never mid-campaign). It names a *place*, not an author, because
the two are not the same question — see the status row below.

| Setting | Loads |
| --- | --- |
| `Bundled` | the copy shipped beside the engine. The default. |
| `Loose` | your install's own gamedir, where a loose `progs.dat` is currently sitting on top of the pak copy. |
| `Pak` | your install's own gamedir. Shown instead of `Loose` when nothing is on top of the pak copy — and offered as a *third* setting when something is, so you can reach the retail file underneath without moving anything. |
| `jsHexen2` | [jsHexen2-progs](https://github.com/KoMiKoZa/jsHexen2-progs), shipped beside the engine and built unmodified. Plays only through Portal of Praevus' gamedir: see below. |

`Pak` only appears when a loose file is actually shadowing a pak copy of the
base game's gamecode; anywhere else it would load the identical file `Loose`
does. The cvar behind the row is `sv_gamecode` (0 = your install, 1 = bundled,
2 = pak only, 3 = jsHexen2). Any other value means 1.

On a dedicated server (`h2ded`) the cvar works the same way: set it, then
`map` starts a game on the new gamecode. `changelevel` and loading a save keep
the gamecode the running game started with.

**jsHexen2** is a third-party bug-fix tree of Raven's game code, and since
2026-12-12 the upstream our own gamecode tracks. Its one `progs.dat` plays both
the original campaign and Portal of Praevus and needs Portal of Praevus data, so
it runs only in the `portals` gamedir: launch with `-portals` (and
`portals/pak3.pak` or its PK3 repack installed) and both campaigns run on it.
Without `-portals` or the expansion data, the game runs in `data1` and gets our bundled gamecode
instead, and the console says so when the map loads:

```
Gamecode jsHexen2 ships no progs.dat for data1: running the bundled Updated copy.
```

### Skull Wizard defensive blink

With bundled Hexenwail gamecode, set `sv_skullblinkcooldown 1` to give
players one second to hit a Skull Wizard after it reappears before it can
dodge another attack by teleporting. The default (`0`) keeps Raven's timing.
The host controls this setting in multiplayer.

### jsHexen2 Progs switches

jsHexen2's optional redesigns are switches, set in **Options → Game →
jsHexen2 Progs**. Our own gamecode reads them too, since it carries jsHexen2's
code; Raven's original gamecode reads none of them. Each is a console variable,
saved in your config, and in multiplayer the host's settings apply.

**Level-Up Text** works per player. Clients that advertise support at
signon get the combined message; older clients keep Raven's messages
even when the host enables the switch.

| Row | Variable | Default | With it on |
| --- | --- | --- | --- |
| Bag Contents | `jsp_baglist` | 0 | Aiming at a backpack within reach lists what's inside. |
| Iron Golem Box | `jsp_golembox` | 0 | Iron golems move in the player's box, so they follow you wherever their body fits. A golem already in play changes box the next time it walks. |
| Hammer Return | `jsp_hammerreturn` | 1 | The Crusader's tomed hammer also strikes enemies on its way back. |
| Level-Up Text | `jsp_levelup` | 1 | Gaining a level shows one message with your class, new level, gains and any new ability, and the console keeps it, instead of Raven's lines at the top of the screen. |
| Loose Drops | `jsp_loosedrops` | 0 | A killed monster throws each dropped item out separately instead of leaving one bag. |
| Monster Motion | `jsp_monstermovement` | 1 | Advanced Monster Movement: monsters turn as they chase you, skirt obstacles and look for stairs. Imps and fallen angels steer in flight. |
| Swim Strokes | `jsp_swimstrokes` | 1 | Swimming plays stroke sounds as you move, not only when you press jump. |
| Tempest Charge | `jsp_tempestcharge` | 1 | The Tempest Staff's normal fire charges: letting go early cancels the ball. Portal of Praevus only. |
| Torch Blaze | `jsp_torchblaze` | 1 | A torch is a large light at full burn and the original size for its last 7 seconds. Read when a torch is lit, so a burning one keeps its size. |
| Smart Tornado | `jsp_tornado` | 0 | The tomed Meteor Staff's tornado prefers visible living targets to movable objects and ignores fixed scenery when choosing a target. |

Set `jsp_monstermovement 0` for classic pursuit and flight. With it on,
Eidolon can take a detour when you hide behind a pillar, and imps can pull
out of a dive and back away after a hit. In Hexenwail's gamecode, spiders
always use classic pursuit to line up their jumps. Patrols, scripted pickups
and swimming keep their own movement rules.

Hexenwail deliberately keeps **six** of these ten switches on for a fresh
install. Bag Contents, Iron Golem Box, Loose Drops and Smart Tornado stay
off to keep Raven's backpack, collision, loot and targeting rules unless
you opt in. Choose **Full** to match jsHexen2's all-on starting settings.
New defaults never overwrite your saved choices.

The **Preset** row above them reads **Raven 1.12a (Classic)** when every switch
is off, **Full** when every switch is on, and **Custom** for anything else, so a
fresh config reads Custom. Pressing it rotates Classic, Full, Custom; Custom
puts back the last mix of your own from this session. The row is worked out
from the switches each time it is drawn, so it never disagrees with them.
Either way the bug fixes in the same code stay on; for Raven's code with no
fixes at all, set **Gamecode from** to `Loose` or `Pak` (`sv_gamecode 0`) on an
install whose `progs.dat` is Raven's.

Mods adding switches show only the markers in the current gamecode,
built-ins first. Without custom switches the menu keeps its ten familiar
rows; `--` means the game doesn't define that switch. With no game running
the built-ins are editable. On a remote server the host's settings apply.
Loose Drops, Tempest Charge and Torch Blaze always use the engine's text.
Mods can supply labels and tips for the other seven without changing the
built-in defaults or the player's choices.

A mod can add a switch with a no-argument HexenC function like this:

```c
string jsp_mymod_big_jump (void)
{
    return "Big Jump|Jump twice as high.|off";
}
```

Read `cvar("jsp_mymod_big_jump")` where the behavior happens. The name must
start with `jsp_` followed by 1–27 letters, digits or underscores. Include
your mod's name: two mods using the same switch share its setting. Existing
console variables, commands and aliases are left alone.

When a map loads, Hexenwail reads the first statement of the compiled marker
without calling it. A literal `return "Label|Tooltip";` starts **on**.
Append `|off` to start off, or use `"Label||off"` without a tooltip. Labels
are cut at 25 characters and tooltips at 256. Empty markers, variables,
computed returns and builds that strip literal names (`hcc -on`) get a
readable label from the name, like **Mymod Big Jump**, and start on. The
list scrolls and leaves room for the selected switch's tooltip. It holds
32 distinct switches per loaded game, including any built-ins it defines.
The console reports overflow. **Classic** and **Full** affect only the
available rows. Saved settings from other mods don't use up menu rows
or affect the preset.

`config.cfg` stores each choice as `register_jsp_switch jsp_name 0` or
`register_jsp_switch jsp_name 1`. Older two-line settings still load.
Mods can register names before the first map. Up to 256 mod names persist;
additional switches work for the session without replacing saved choices.
Remove obsolete registrations from `config.cfg` with the game closed to
free space.

Pass `-vanillaprogs` to ignore the bundled gamecode entirely and load whatever
your own `data1/` or `portals/` contains — worth quoting in a bug report, since
it says precisely which gamecode you reproduced against. It outranks every
setting above. Deleting the bundled directory has the same effect.

Which gamecode actually loaded is printed to the console at map load, ending in
whose code it is (`Raven 1.11`, `hexenwail-<date>`, `hexenwail (undated)`,
`jsHexen2+ <version>` or `Third-party`) — the same string the **Gamecode loaded** row in that menu shows:

```
Gamecode: progs.dat from /path/to/progs.dat (H2/v1.11, file crc 12345) -- Raven 1.11
```

If you asked for your install's own file and got Hexenwail gamecode anyway, the
engine says so and names the file to remove:

```
WARNING: gamecode source is set to the game's own file, but
  /path/to/data1/progs.dat
is Hexenwail gamecode, not your install's original.
Remove or rename it to get Raven's.
```

That happens on installs where an older release's gamecode was hand-copied into
`data1/`. A loose file always outranks the pak copy of the same name, so the
retail `PROGS.DAT` inside `pak0.pak` is unreachable while it is there — either
remove it, or use the `Pak` setting.

## Shots from the weapon

In stock Hexen II every player missile starts at eye height, a few units in
front of the camera, so it seems to come out of the middle of the screen while
the weapon is drawn below it. **Options → Game → Shots From** changes where
your own shots are *drawn* from:

| Setting | Your missiles are drawn from |
| --- | --- |
| `eye` | the centre of the view, as in stock Hexen II. |
| `weapon` | the weapon's muzzle, where the view model's tip is drawn. The default. |

The cvar behind the row is `cl_muzzle` (0 = eye, 1 = weapon). It only changes
the picture. The missile itself still starts at the eye and flies the stock
path: with `weapon`, the engine draws your new missile at the muzzle and slides
the drawn position onto the real path over `cl_muzzle_time` seconds (0.1 by
default), and from then on what you see is where the missile is. Aim, what it
hits and where are exactly as stock, in single player and online, with any
mod's gamecode. Each player picks it for themselves.

The weapon is drawn in front of the world, so it never pokes into a wall. A
shot still within the weapon's reach is drawn the same way, so the shot and
the weapon cover each other as they really stand: the bone shards leave from
the casting hand instead of seeming to come from behind it. Once the shot is
past the far side of the weapon it is drawn with the world again.

It covers every missile a player weapon fires in the base game and the Portal
of Praevus, the Demoness included, and the bone shards spell. The tomed magic missile is the one exception: it
starts 48 units out, too far from the gun to slide, and is drawn as stock. Melee, the
sunstaff beam and the Demoness's flame-stream puffs stay where they are. A shot
is not moved when there is no gun on screen to start it from (chase view,
`r_drawviewmodel 0`, intermission, while dead), when a wall stands between the
muzzle and the real missile, or when the two are more than 40 units apart.

To change how much of the weapon you see without changing the world view,
set `r_viewmodel_fov` to a vertical angle in degrees. Positive values are
limited to 30–170. Set it to `0` (the default) to use the world view again.
The muzzle follows this setting, `cl_gun_fovscale` and `cl_gun_x`/`y`/`z`
in both hardware and software rendering.

A new missile counts as yours when it first appears within 48 units in front
of your eye. In single player and on a server you host, the server then says
exactly whose it is and whether it moves, and it must come just after you
pressed attack. On someone else's server, and in demos, it must also be nearer
your eye than any other entity (a monster's shot starts at the monster) and
come just after you pressed attack (demos carry no input, so there the press
is not checked). Nothing there says whether it moves, so it is not drawn at
all until the next server update (normally one server tick): if that update shows it
flying out along your view, it appears at the muzzle and slides from there; if
not, it appears in its own place, never moved. Something that stands still,
such as the spellbook's hand flash, therefore appears one tick late and is
never drawn off its place. A new shot that leaves one of your sliding shots in
flight, like the raven staff's split ravens, carries on that shot's slide.

In HexenWorld it also needs `cl_muzzle_hw 1` (**Options → Game → HW Shots From**). The default is `0`, which leaves
HexenWorld drawing every shot as stock. It covers the Necromancer's bone
shards and tomed bone ball; the Assassin's crossbow bolts (every bolt of the
volley), scarab staff drill, tomed scarab ball (its wings slide with it) and
grenades (the tomed big one too); the Paladin's axe blades and, tomed, the
vorpal sword's shot and the purifier's fireball; the Crusader's ice mace shards
(and tomed blizzard ball), meteor staff meteors (tomed too) and tomed
warhammer throw; the Necromancer's magic missile (and its tomed volley of
three), raven staff shot, whose shots split in flight carry on its slide, and
tomed raven staff missile; and the Demoness's blood rain, acid orb (and tomed
blob) and lightning ball.
A HexenWorld server never says whose a shot is, so a shot counts as yours when
the weapon in your hands is the one that fires it, it first appears within 48
units in front of your eye and nearer your eye than anything else, and it
arrives within 0.5 seconds plus your round trip of your last attack (the round
trip is measured on the connection and counted up to 0.5 seconds). The
crossbow, the scarab staff and the tomed bone ball fire once per attack, so a
second such shot off the same tap is not taken as yours; a held button fires
again and each of its shots is, and a crossbow volley slides all its bolts.
The bone shards spell sprays several shards per press, and each slides. The
other weapons fire once per attack too: the tomed axe's two blades and the blood
rain's three tomed drops slide together, and the server sending a flying shot
again on its way (it does, every 0.2 or 0.3 seconds) does not restart it.
The magic missile, blizzard ball and raven staff shot reach the client as
bare positions, already a server tick or two out (up to about 200 units), so
they count as yours when they lie within 32 units of your line of sight
rather than 48 of your eye, with nobody standing on the way out to them, and
they leave the gun a little faster for the slide. Each is followed from one
server update to the next by position and heading; if it turns out not to be
flying out along your view, or another shot's missile comes close enough
that the two could be mixed up, it goes back to its real place. The warhammer,
the grenades, the tomed scarab ball and the tomed raven staff's missile come as
ordinary entities, first seen where the server spawned them or a tick on, and
are judged the same way, off your line of sight; once one has moved, if it is
not flying out along your view, it goes back to its real place. A warhammer
thrown more than about 20 degrees upward spawns behind your eye and is drawn
as stock. The tomed raven staff's
ravens burst from that missile half a second out, not from the gun, so they
never slide; and the beams and streams (the sunstaff, the cube's beam, chain
lightning, the flame orb's fire wall and power flame) have nothing to slide. The
shot you see is where the server fired it, one round trip ago, so moving fast
on a high ping can put it more than 40 units from the muzzle, and then it is
not moved.

`cl_muzzle_debug 1` prints each decision and, every frame, the real and drawn
position of each sliding shot. `cl_muzzle_debug 2` does the same and, for
testing only, treats a local game as if its server were remote.

## Gun height, texture cap, frame sync and fly

Four settings with Ironwail's names and meanings (#1274):

- `r_viewmodel_quake` (default `1`, saved): raises the weapon a little at
  `viewsize` 80 to 140, the way Hexen II always has. `0` turns that off, which
  is Ironwail's default look.
- `gl_max_size` (default `0`): the largest texture size the engine uploads. `0`
  is whatever the driver allows; any other value is rounded up to a power of
  two, so `gl_max_size 256` keeps every texture at 256x256 or smaller. It saves
  video memory on small cards and takes effect at the next map load or
  `vid_restart`. Lightmaps are not affected.
- `gl_finish` (default `0`): `1` waits for the GPU to finish the previous frame
  before drawing the next one. That can cut input lag when the GPU is the
  bottleneck, at some cost in frame rate. Under `-gpu` it waits for every frame
  in flight.
- `fly`, `fly 1`, `fly 0`: toggle flying, or turn it on or off, in single player
  at skill 0 to 2, like `noclip`. It sets nothing else, so Raven's own flight
  cheat (`impulse 39`) and the Ring of Flight still behave as they always have.

## Notify fade, console speed and map visibility

Ironwail's defaults, taken in #1273:

- `con_notifyfade` (default `0`, saved): `1` fades the notify lines at the top
  of the screen out over the last `con_notifyfadetime` seconds (default `0.5`)
  instead of removing them all at once.
- `scr_conspeed` (default `2000`, saved): see
  [Menu size and contrast](#menu-size-and-contrast).
- `r_novis` (default `0`, now saved): `1` draws the whole map, ignoring the
  visibility data, for maps whose vis is broken. It is saved like upstream's,
  so turn it back off with `r_novis 0` when you are done.

`r_simd` (default `1`) is the one Ironwail saves and this engine does not. It
compares SSE2 and scalar rendering: set it to `0` to disable SIMD for mipmap
generation and CPU dynamic lightmap updates. A saved `0` would keep that test
running silently after a restart.

## Server tick rate

The server and physics run at 72 Hz, set by `sv_physfps` (default `72`, clamped
to `10`–`250`). The stock engine's listen server ran at 20 Hz, which capped every
QC think chain scheduled shorter than a tick, coarsened monster attack cadence,
and broke strafe-jump acceleration.

`sys_ticrate` is a *different*, dedicated-server-only cvar and does not affect a
listen server or single player.

Almost all mods are unaffected, but one HexenC idiom — `velocity = delta * 20`,
where the `20` is really a hardcoded `1 / frametime` — silently changes from an
exact snap into a lagging follow. If a mod's held or per-frame-positioned entity
trails the player and is *exact* at `sv_physfps 20`, that is the cause. See
[docs/MODDING_TICKRATE.md](docs/MODDING_TICKRATE.md) for the mechanism, what to
write instead, and how to tell it apart from client-side interpolation.

## Surround sound

Sound is stereo unless you ask for more at startup:

```
hexenwail -sndchannels 6     # 5.1
hexenwail -sndchannels 8     # 7.1
hexenwail -sndchannels 4     # quad (4.0)
```

`2` is the default and plays exactly as before; `-sndmono` still wins over
`-sndchannels`. Unlike Sample Rate, the speaker layout is a launcher setting only.

Each sound is panned between the two speakers either side of it (constant
power, so it does not get louder or quieter as it moves around you), with the
centre speaker taking sources straight ahead. Your own sounds and the ambient
water and wind stay on the front pair, as stereo plays them, and so does music.
The LFE (subwoofer) channel gets nothing of its own; a receiver with bass
management sends it the low end of the other speakers.

The console line at startup says what you got, e.g.
`Audio: 44100 Hz, 16-bit 5.1 surround, PipeWire`. If the device has
fewer speakers than you asked for, the engine mixes for the largest layout it
can carry and says so (`SDL audio: device has 2 channels, mixing stereo instead
of 5.1 surround`). Surround needs the SDL audio driver, the default; `-sndalsa`
plays stereo.

## Steam Deck

Add Hexenwail to Steam, then right-click it → Properties → Controller → set the override to **Gamepad** (or "Gamepad with Joystick Trackpad"). The default Desktop layout emulates keyboard input instead of passing the controller through to SDL.
