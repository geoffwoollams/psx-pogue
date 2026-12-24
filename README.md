<p align="center"><img src=".github/psx-pogue.svg" width="128" alt=""></p>

<h1 align="center">psx-pogue</h1>

<p align="center"><i>PlayStation games for Pogue.</i></p>

Runs PlayStation 1 games for [Pogue](https://github.com/geoffwoollams/pogue). It is
[SwanStation](https://github.com/libretro/swanstation) without an interface: no menus, launcher or settings window. The game opens
in a window of its own, with its own name, and the program ends when the game does.

It is one program of 12 MB (3.3 MB to download) for 64-bit Linux (glibc 2.35 or later), on x86-64, or on ARM64
(experimental). It needs OpenGL 3.3, in software if need be, and no BIOS: a free one is built in.

## Using it

```
psx-pogue info PATH                # the games at PATH: names, serials, regions, discs (JSON), without starting them
psx-pogue settings                 # what --set takes (JSON)
psx-pogue controllers              # the controllers plugged in (JSON)
psx-pogue launch PATH              # shows the game, returns when it ends
    --title NAME         the window's title
    --disc PATH          a disc of the game's set, in order; once for each
    --player DEVICE=N    gives a controller's id, or keyboard, to player N; the rest are player 1's
    --only-players       the rest are nobody's: the game and its menu ignore them, the keyboard and mouse included
    --windowed           starts in a window rather than full screen
    --set NAME=VALUE     a setting
    --bios PATH          the BIOS of a console you own, in place of the free one built in
psx-pogue version
```

`PATH` is a disc image (`.cue`, `.bin`, `.chd`, `.pbp`, `.iso`, `.img`, `.mds`, `.ecm`, or a list of discs, `.m3u`) or a folder with
games anywhere in it. `launch` finds the other discs of a set by itself when they are beside the first.

What goes wrong is told as `{"error": {"code": ..., "message": ...}}` with exit status 1.

### Settings

| | |
|---|---|
| `resolution=auto` | times the console's own, `1` to `8`; `auto` fits the display |
| `widescreen=off` | `on`: 3D scenes fill a 16:9 picture |
| `texture_filter=off` | `bilinear`, `jinc2`, `xbr` |
| `steady_3d=on` | 3D without the console's wobble (PGXP) |
| `true_color=on` | smooth shades in place of dots |
| `screen=smooth` | `sharp`, `scanlines` |
| `fast_loading=off` | `on`: the disc is read four times as fast |
| `controller=auto` | `analog`: sticks on from the start; `digital`: the controller without sticks |
| `rumble=on` | |
| `memory_cards=game` | `shared`: one card for all games |
| `second_card=off` | `on`: a card in the second slot |
| `sixty_hz=off` | `on`: European games at 60 Hz, a fifth faster |
| `link_cable=on` | `off`: no link cable |
| `lan_peers=` | other computers to look for with it: addresses or names, with commas between |
| `show_fps=off` | |
| `volume=` | 0 to 100; as it was last time without it |
| `renderer=auto` | `opengl`, `software` |
| `graphics_card=auto` | `fast`, `saving`: which, where there are two |
| `core.NAME=VALUE` | any of SwanStation's own |

### Playing

The menu (save and load state, change disc, volume, screenshot, quit) opens with the Guide button, View+B, or Shift+Esc. F11 or
Alt+Enter goes in and out of full screen. Keys: arrows for the direction pad, WASD and IJKL for the sticks, Space, C, R
and F for cross, circle, square and triangle, Q and E for L1 and R1, Z and X for L2 and R2, Enter for start, Tab for select.

### Two consoles

Games for two consoles and a link cable work between two computers: start the same disc on both, with the same version of psx-pogue,
and choose the game's link mode. They find each other on a local network and over a VPN such as Tailscale; a computer that isn't found
can be named with `lan_peers`, on one side. A firewall has to let UDP ports 45380 to 45387 through. The menu doesn't pause a linked
game, and states can't be loaded in one.

### Files

Memory cards, states, the cache of shaders and `log.txt` live in `~/.local/share/psx-pogue/`, or in the folder `PSX_POGUE_DATA` names.
Nothing is ever written beside a game.

## Licences

psx-pogue's own work is under the GNU General Public License 3.0 or later ([LICENSE](LICENSE)). SwanStation, and so the program as a whole, is
under version 3.0. A release has the licences of
everything in it in `THIRD-PARTY`, and all the source beside it.

One term is added under section 7(b) of the GPL 3: the attribution **"Based on psx-pogue by Geoff Woollams,
https://github.com/geoffwoollams/psx-pogue"** must be kept in every copy, modified version and work based on it. [NOTICE](NOTICE)
says where. It is for psx-pogue's own work, not SwanStation's.

The source of all it is made from is in `upstream/`, as its authors have it, each under its own licence. Our changes to it are in `patches/`.

The names of games come from [Redump](https://redump.info).

The built-in BIOS is [OpenBIOS](https://github.com/pcsx-redux/nugget), under the MIT licence. There is
nothing of Sony's in this repository or its releases, and no games. PlayStation is a trademark of Sony Interactive Entertainment,
which has no part in this project.
