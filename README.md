<p align="center"><img src=".github/psx-pogue.svg" width="128" alt=""></p>

<h1 align="center">psx-pogue</h1>

<p align="center"><i>PlayStation games for Pogue.</i></p>

Runs PlayStation 1 games for [Pogue](https://github.com/geoffwoollams/pogue). It is
[SwanStation](https://github.com/libretro/swanstation) without an interface: no menus, launcher or settings window. The game opens
in a window of its own, with its own name, and the program ends when the game does.

It is one program for 64-bit Linux on x86-64 (glibc 2.35 or later). It needs OpenGL 3.3, in
software if need be, and no BIOS: a free one is built in.

## Using it

```
psx-pogue launch "My Game.cue" --set widescreen=on
```

It plays disc images (`.cue`, `.bin`, `.chd`, `.pbp`, `.iso`, `.img`, `.mds`, `.ecm`, or a list of discs, `.m3u`) and finds the other discs of
a set by itself when they are beside the first. The other commands and options, the keys, and games that need an `.sbi` file are in
[Using it without Pogue](https://github.com/geoffwoollams/psx-pogue/wiki/Using-it-without-Pogue), and all the settings in [Settings](https://github.com/geoffwoollams/psx-pogue/wiki/Settings).

`psx-pogue update` gets the newest release and puts it in place of this one; saves, states and settings stay. Pogue updates
the copy it has by itself.

The menu (save and load state, change disc, volume, screenshot, quit) opens with View+B on a controller or Shift+Esc. F11 or
Alt+Enter goes in and out of full screen.

Games for two consoles and a link cable work between two computers, on a local network or over a VPN such as Tailscale: start the same disc on
both, with the same version of psx-pogue, and choose the game's link mode. A firewall has to let UDP ports 45380 to 45387 through. More is in
[Playing together](https://github.com/geoffwoollams/psx-pogue/wiki/Playing-together).

Memory cards, states and `log.txt` live in `~/.local/share/pogue/runnerdata/psx-pogue/`. Nothing is ever written beside a game. When something goes wrong, see
[Troubleshooting](https://github.com/geoffwoollams/psx-pogue/wiki/Troubleshooting).

## Compared to SwanStation

- A program of its own, with no front end to set up: a game opens in its own window, with a menu for saved states, discs, volume and
  screenshots.
- Games for two consoles and a link cable work between two computers, on a local network or a VPN.
- No BIOS to find: a free one is built in.
- Faster with steady 3D (PGXP): 9 to 24 % more speed with no frame limit, measured in four games on a laptop.
- Shaders are made before the game starts, so the stutters of a first run are gone in the four games measured.
- Repaired: a game that runs off into nowhere no longer freezes the program, and a save made while a slow disk is still writing the last one
  is written too.
- Damaged disc images are refused with an error, and what arrives over the link cable's network is checked.

## Thanks

To the developers of [SwanStation](https://github.com/libretro/swanstation), and of DuckStation, which it came from. To the authors of
[OpenBIOS](https://github.com/pcsx-redux/nugget), to [Redump](https://redump.info) for the names of games, and to the authors of SDL and the
other libraries.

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
