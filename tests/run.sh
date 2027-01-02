#!/bin/bash
# Tests dist/psx-pogue with small discs of its own (tests/images.py): no games, no window, no sound. About half a minute.
# usage: tests/run.sh    SLOWER=N gives everything N times as long. What it made stays in build/tests/ to look at.
cd "$(dirname "$0")/.." || exit 1
work=$PWD/build/tests program=${PSX_POGUE:-$PWD/dist/psx-pogue} slower=${SLOWER:-1} failed=0 passed=0
rm -rf "$work"; mkdir -p "$work/discs"
# no way to the real desktop, its D-Bus or its speakers, whatever a driver tries
export XDG_RUNTIME_DIR=$work/run; mkdir -m 700 "$XDG_RUNTIME_DIR"
export WAYLAND_DISPLAY=/nonexistent DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent PIPEWIRE_REMOTE=none PULSE_SERVER=unix:/nonexistent ALSA_CONFIG_PATH=/nonexistent
unset DISPLAY XAUTHORITY
# nor to a real controller: only the scripts' own
export SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=0xffff/0xffff
python3 tests/images.py "$work/discs"
command -v chdman > /dev/null && chdman createcd -i "$work/discs/Test Game (Europe).cue" -o "$work/discs/packed.chd" > /dev/null 2>&1
# a disc whose sectors have no headers, as a CD (how many PlayStation 2 DVDs are kept) and as a DVD
if command -v chdman > /dev/null; then
    chdman createcd -i "$work/discs/odd/ps2-plain.cue" -o "$work/discs/odd/ps2-cd.chd" > /dev/null 2>&1
    chdman createdvd -i "$work/discs/odd/ps2.iso" -o "$work/discs/odd/ps2-dvd.chd" > /dev/null 2>&1
    chdman createcd -i "$work/discs/odd/flat.cue" -o "$work/discs/odd/flat.chd" > /dev/null 2>&1
fi
before=$(cd "$work/discs" && find . | sort | xargs -d '\n' stat -c '%n %s %Y' | sha256sum)
ok() { passed=$((passed + 1)); }
bad() { failed=$((failed + 1)); echo "FAILED: $1"; }
# a value in JSON: json FILE EXPRESSION
json() { python3 -I -c 'import json, sys
d = json.load(open(sys.argv[1]))
print(eval(sys.argv[2]))' "$1" "$2" 2>&1 | tail -1; }
info() { # PATH EXPRESSION EXPECTED
    timeout $((30 * slower)) "$program" info "$work/discs/$1" > "$work/info.json" 2> "$work/info.err"
    local got; got=$(json "$work/info.json" "$2")
    [ "$got" = "$3" ] && ok || bad "info $1: $2 is $got, not $3"
    # what breaks the look at an image is no answer, though it is called damaged too
    grep "came to nothing" "$work/info.err" && bad "info $1: it wasn't refused, but broke the look at it"
}
info "Test Game (Europe).cue" 'd[0]["name"], d[0]["serial"], d[0]["region"], len(d)' "('Test Game', 'SLES-99901', 'Europe', 1)"
info "Test Game (Europe).bin" 'd[0]["id"]' SLES-99901
info alone 'd[0]["path"].split("/")[-1]' "Alone (Europe).bin"
info eboot/EBOOT.PBP 'd[0]["id"]' SLES-99901
[ -f "$work/discs/packed.chd" ] && info packed.chd 'd[0]["id"]' SLES-99901
info set 'len(d), len(d[0]["discs"]), d[0]["disc_count"], d[0]["id"]' "(1, 2, 2, 'SLES-99902')"
info "set/Two Discs (Europe) (Disc 2).cue" '[x.split("(")[-1] for x in d[0]["discs"]]' "['Disc 1).cue', 'Disc 2).cue']"
info list/both.m3u 'len(d[0]["discs"])' 2
info odd/no-serial.cue 'd[0]["serial"] == "" and d[0]["id"].startswith("DISC-")' True
for each in ps2.bin:ps2-disc ps2.cue:ps2-disc ps2.iso:ps2-disc ps2-plain.cue:ps2-disc ps2-plain.bin:ps2-disc flat.cue:unsupported-image flat.iso:unsupported-image other.bin:not-playstation other.cue:not-playstation \
    cut.cue:damaged empty.bin:damaged noise.bin:not-playstation noise.chd:damaged noise.pbp:damaged tracks.pbp:damaged names.pbp:damaged far.mds:damaged far.ecm:damaged no-bin.cue:damaged loop.m3u:damaged \
    text.txt:unsupported-image nothing-here.cue:missing; do
    info "odd/${each%:*}" 'd["error"]["code"]' "${each#*:}"
done
command -v chdman > /dev/null && for each in ps2-cd.chd:ps2-disc ps2-dvd.chd:ps2-disc flat.chd:unsupported-image; do
    info "odd/${each%:*}" 'd["error"]["code"]' "${each#*:}"
done
"$program" update now 2> /dev/null; [ $? = 2 ] && ok || bad "update takes nothing else"
mkdir -p "$work/pogue/a/runtime"; cp "$program" "$work/pogue/a/runtime/psx-pogue"
got=$("$work/pogue/a/runtime/psx-pogue" update 2>&1); [ "$? $got" = "1 psx-pogue: this one belongs to Pogue, which updates it" ] && ok || bad "update of Pogue's own copy: $got"

# play NAME PATH EXPECTED-STATUS [OPTION...] < SCRIPT, whose @ is the test's own folder
play() {
    local name=$1 path=$2 status=$3; shift 3
    local dir=$work/$name; mkdir -p "$dir"; sed "s#@#$dir/#g" > "$dir/script"
    env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy HOME="$dir" PSX_POGUE_DATA="${DATA:-$dir/data}" \
        PSX_POGUE_SCRIPT="$dir/script" timeout -k 5 $((60 * slower)) "$program" launch "$path" --windowed "$@" > "$dir/out" 2> "$dir/err"
    local got=$?
    [ $got = "$status" ] && ok || bad "$name: exit status $got, not $status: $(cat "$dir/err" | head -3)"
}
code() { local got; got=$(json "$work/$1/out" 'd["error"]["code"]'); [ "$got" = "$2" ] && ok || bad "$1: code $got, not $2"; }
colour() { python3 -I - "$@" <<'P'
# the colour in the middle of a PNG, as red green blue
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
width, height, depth, kind = struct.unpack(">IIBB", data[16:26])
at, packed = 8, b""
while at < len(data):
    size, name = struct.unpack(">I4s", data[at:at + 8])
    if name == b"IDAT": packed += data[at + 8:at + 8 + size]
    at += size + 12
each = {2: 3, 6: 4}[kind]
rows, before = zlib.decompress(packed), bytes(width * each)
for y in range(height // 2 + 1):
    how, row = rows[y * (width * each + 1)], bytearray(rows[y * (width * each + 1) + 1:(y + 1) * (width * each + 1)])
    for i in range(len(row)):
        a, b, c = row[i - each] if i >= each else 0, before[i], before[i - each] if i >= each else 0
        p = a + b - c
        near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
        row[i] = row[i] + [0, a, b, (a + b) // 2, near][how] & 255
    before = row
print(*before[width // 2 * each:width // 2 * each + 3])
P
}
log() { grep -q "$2" "$work/$1/data/log.txt" && ok || bad "$1: no \"$2\" in log.txt"; }
game="$work/discs/Test Game (Europe).cue"

{ passed=0 failed=0
play starts "$game" 0 --title "A Game" <<'S'
fast on
500 shot @1.png
510 save 3
700 shot @2.png
710 load 3
711 shot @3.png
720 quit
S
# the program's screen is red with some green, and more green later; a state goes back
read -r red green blue <<< "$(colour "$work/starts/1.png")"; read -r _ later _ <<< "$(colour "$work/starts/2.png")"
read -r _ back _ <<< "$(colour "$work/starts/3.png")"
[ "$red" -gt 240 ] && [ "$blue" -lt 60 ] && [ "$later" != "$green" ] && ok || bad "the picture: $red $green $blue, then $later"
[ $((back - green)) -ge -12 ] && [ $((back - green)) -le 12 ] && ok || bad "a loaded state's picture: $back, not about $green"
# Presses are short, as the menu repeats one that is held. Mesa's software OpenGL, if it is that, needn't draw here (LP_NO_RAST)
LP_NO_RAST=true play menu "$game" 0 --title "A Game" <<'S'
fast on
510 menu
530 press down 2
540 press down 2
550 press down 2
560 press down 2
570 press down 2
580 press cross 2
610 window @menu.png
620 press circle 2
650 quit
S
# two thirds of the 768 lines of SDL's offscreen display, and one title bar of 32
size=$(python3 -I -c 'import struct, sys; print(*struct.unpack(">II", open(sys.argv[1], "rb").read()[16:24]))' "$work/menu/menu.png")
[ "$size" = "682 544" ] && ok || bad "the window is $size, not 682 544"
[ "$(find "$work/menu" -name 'A Game *.png' | wc -l)" = 1 ] && ok || bad "the menu's screenshot"
[ -s "$work/starts/data/states/SLES-99901/slot3.state" ] && ok || bad "no state's file"
[ "$(stat -c %s "$work/starts/data/cards/SLES-99901/card1.mcd" 2> /dev/null || echo none)" = none ] && ok || bad "a card nothing was saved to"
echo "$passed $failed" > "$work/1.count"; }  > "$work/1.log" 2>&1 &

{ passed=0 failed=0
play software "$game" 0 --set renderer=software --set screen=sharp --set show_fps=on <<'S'
fast on
500 shot @1.png
510 term
S
read -r red _ blue <<< "$(colour "$work/software/1.png")"; [ "$red" -gt 240 ] && [ "$blue" -lt 60 ] && ok || bad "the software renderer's picture"
log software "told to end"
# what is written while the cache is cut off from memory, and how long loads take while the GTE is busy (images.py)
play cache "$work/discs/cache/Cache Test (Europe).cue" 0 --set renderer=software <<'S'
fast on
300 shot @1.png
310 quit
S
read -r red green blue <<< "$(colour "$work/cache/1.png")"
[ "${green:-0}" -gt 150 ] && [ "$red" -lt 60 ] && ok || bad "the cache and the GTE: ${red:-nothing} $green $blue, step $(((${blue:-0} + 8) / 16))"
# past the memory controller's registers, RAM from its mirrors, a jump to where nothing is; after a state too
play bounds "$work/discs/bounds/Bounds Test (Europe).cue" 0 --set renderer=software <<'S'
fast on
300 shot @1.png
310 save 1
320 load 1
400 shot @2.png
410 quit
S
for each in 1 2; do
    read -r red green blue <<< "$(colour "$work/bounds/$each.png")"
    [ "${green:-0}" -gt 150 ] && [ "$red" -lt 60 ] && ok || bad "the ends of memory: ${red:-nothing} $green $blue, step $(((${blue:-0} + 8) / 16))"
done
LP_NO_RAST=true play change "$work/discs/set/Two Discs (Europe) (Disc 1).cue" 0 <<'S'
fast on
300 disc 2
400 save 1
410 disc 1
500 load 1
510 quit
S
log change "disc: 2 of 2"; log change "state 1: loaded"
LP_NO_RAST=true play second "$work/discs/set/Two Discs (Europe) (Disc 2).cue" 0 <<< "1 quit"
for f in alone eboot/EBOOT.PBP packed.chd odd/no-serial.bin; do
    [ -e "$work/discs/$f" ] || continue
    play "kind-${f//\//-}" "$work/discs/$f" 0 <<< "fast on
600 shot @1.png
601 quit"
    read -r red _ blue <<< "$(colour "$work/kind-${f//\//-}/1.png")"; [ "$red" -gt 240 ] && [ "$blue" -lt 60 ] && ok || bad "$f's picture"
done
echo "$passed $failed" > "$work/2.count"; } > "$work/2.log" 2>&1 &

# which of these made-up graphics cards is taken: cards NAME "ADDRESS VENDOR DRIVER FIRST"... then the game's options in CARDS
cards() {
    local name=$1 each address vendor driver first; shift
    for each; do
        read -r address vendor driver first <<< "$each"
        mkdir -p "$work/pci-$name/$address/drm/renderD250"; ln -s "/drivers/$driver" "$work/pci-$name/$address/driver"
        echo 0x030000 > "$work/pci-$name/$address/class"; echo "$vendor" > "$work/pci-$name/$address/vendor"; echo "$first" > "$work/pci-$name/$address/boot_vga"
    done
    # no real card's driver is asked to draw: which one is written down before that
    PSX_POGUE_PCI=$work/pci-$name play "card-$name" "$game" 0 $CARDS <<< "3 quit"
}
chosen() { local got; got=$(sed -n 's/^graphics card: \(.*\) chosen.*/\1/p' "$work/card-$1/data/log.txt" | head -1); [ "$got" = "$2" ] && ok || bad "card $1: $got chosen, not $2"; }
intel="0000:00:02.0 0x8086 i915 1" nvidia="0000:01:00.0 0x10de nvidia 0" amd="0000:03:00.0 0x1002 amdgpu 0" arc="0000:04:00.0 0x8086 xe 0"
{ passed=0 failed=0
unset DRI_PRIME __NV_PRIME_RENDER_OFFLOAD __GLX_VENDOR_LIBRARY_NAME __EGL_VENDOR_LIBRARY_FILENAMES
CARDS= cards auto "$intel" "$nvidia"; chosen auto 0000:01:00.0
CARDS="--set graphics_card=fast" cards fast "$intel" "$amd"; chosen fast 0000:03:00.0
CARDS="--set graphics_card=saving" cards saving "$nvidia" "$intel"; chosen saving 0000:00:02.0
CARDS= cards arc "$intel" "$arc"; chosen arc 0000:04:00.0
CARDS= cards one "$intel"; chosen one ""
CARDS="--set renderer=software" cards processor "$intel" "$nvidia"; chosen processor ""
DRI_PRIME=1 CARDS= cards told "$intel" "$nvidia"; chosen told ""
log card-told "left to DRI_PRIME=1"
# a driver that crashes as the game starts: the next card, then the desktop's choice, and only then the end
PSX_POGUE_PCI=$work/pci-auto play card-crash "$game" 139 <<< "0 crash"; code card-crash crashed
got=$(sed -n 's/^graphics card: \(.*\) chosen.*/\1/p; s/^graphics card: \(left.*\)/\1/p' "$work/card-crash/data/log.txt" | tr '\n' ,)
[ "$got" = "0000:01:00.0,0000:00:02.0,left to the desktop," ] && ok || bad "after a crash: $got"
echo "$passed $failed" > "$work/4.count"; } > "$work/4.log" 2>&1 &

{ passed=0 failed=0
LP_NO_RAST=true play crash "$game" 139 <<< "10 crash"; code crash crashed
play ps2 "$work/discs/odd/ps2.cue" 1 <<< "1 quit"; code ps2 ps2-disc
play several "$work/discs" 1 <<< "1 quit"; code several several-games
play setting "$game" 1 --set resolution=99 <<< "1 quit"; code setting bad-setting
play setting2 "$game" 1 --set nothing=1 <<< "1 quit"; code setting2 bad-setting
play player "$game" 1 --player keyboard=9 <<< "1 quit"; code player bad-player
play bios "$game" 1 --bios "$work/discs/odd/noise.bin" <<< "1 quit"; code bios bad-bios
DATA=/proc/nothing play folder "$game" 1 <<< "1 quit"; code folder data-folder
play option "$game" 2 --nonsense x <<< "1 quit"
mkdir -p "$work/window"
env SDL_VIDEO_DRIVER=nonsense PSX_POGUE_DATA="$work/window/data" timeout $((20 * slower)) "$program" launch "$game" > "$work/window/out" 2> /dev/null; code window no-window
# the same game twice, with the same cards
LP_NO_RAST=true DATA=$work/twice play twice-1 "$game" 0 <<< "150 quit" &
for ((i = 0; i < 300 * slower; i++)); do grep -qs "^started" "$work/twice/log.txt" && break; sleep 0.1; done
LP_NO_RAST=true DATA=$work/twice play twice-2 "$game" 1 <<< "1 quit"; code twice-2 already-running; wait $!
# files of the player's that are broken
mkdir -p "$work/broken/data/cards/SLES-99901" "$work/broken/data/states/SLES-99901"
echo x > "$work/broken/data/cards/SLES-99901/card1.mcd"; echo x > "$work/broken/data/states/SLES-99901/slot1.state"
head -c 200000 /dev/urandom > "$work/broken/data/states/SLES-99901/slot2.state"
play broken "$game" 0 <<< "fast on
100 load 1
110 load 2
120 load 3
600 shot @1.png
601 quit"
[ -f "$work/broken/data/cards/SLES-99901/card1.mcd.damaged" ] && ok || bad "a broken card is kept"
read -r red _ blue <<< "$(colour "$work/broken/1.png")"; [ "$red" -gt 240 ] && [ "$blue" -lt 60 ] && ok || bad "the game goes on after a broken state"
# A card is written while the game goes on, also what is saved while a slow disk still has the last one, and again after a disk that
# couldn't. The game is killed then, so that nothing else has written it: kept NAME LAST-BYTE < SCRIPT
kept() {
    local dir=$work/$1 card=$work/$1/data/cards/SLES-99901/card1.mcd got; mkdir -p "$dir"; cat > "$dir/script"
    [ $1 = no-room ] && mkdir -p "$card.new"
    env LP_NO_RAST=true SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy HOME="$dir" PSX_POGUE_DATA="$dir/data" \
        PSX_POGUE_SCRIPT="$dir/script" "$program" launch "$game" --windowed > "$dir/out" 2> "$dir/err" &
    local pid=$!
    for ((i = 0; i < 600 * slower; i++)); do
        [ $1 = no-room ] && grep -qs "can't be written" "$dir/data/log.txt" && rmdir "$card.new" 2> /dev/null
        got=$(tail -c 1 "$card" 2> /dev/null | od -An -tx1); [ "$got" = " $2" ] && break; sleep 0.05
    done
    kill -KILL $pid; wait $pid 2> /dev/null
    [ "$got" = " $2" ] && ok || bad "$1: the card ends with $got, not $2"
}
kept slow-disk ff <<< "fast on
40 hang disk 3
50 card
100 card"
kept no-room 00 <<< "fast on
50 card"
# the menu's volume is there the next time
LP_NO_RAST=true play volume "$game" 0 <<< "10 volume 40
11 volume 35
12 quit"
[ "$(cat "$work/volume/data/volume" 2> /dev/null)" = 35 ] && ok || bad "the volume isn't kept"
echo "$passed $failed" > "$work/3.count"; } > "$work/3.log" 2>&1 &

# The main thread gets stuck, and the game is told to end: it has to be gone in MOST milliseconds, counted from the signal, or
# from the "hang" in the log where the script does what the player does.
# stuck NAME MOST term|script [OPTION...] < SCRIPT
stuck() {
    local name=$1 most=$2 how=$3 dir=$work/$1; shift 3
    mkdir -p "$dir"; cat > "$dir/script"
    env LP_NO_RAST=true SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy HOME="$dir" PSX_POGUE_DATA="$dir/data" \
        PSX_POGUE_SCRIPT="$dir/script" "$program" launch "$game" --windowed "$@" > "$dir/out" 2> "$dir/err" &
    local pid=$! start took got
    for ((i = 0; i < 600 * slower; i++)); do grep -qs "^hang" "$dir/data/log.txt" && break; sleep 0.05; done
    if [ "$how" = term ]; then sleep 0.5; start=${EPOCHREALTIME/./}; kill -TERM $pid; else start=${EPOCHREALTIME/./}; fi
    while kill -0 $pid 2> /dev/null; do [ $(((${EPOCHREALTIME/./} - start) / 1000)) -lt $((30000 * slower)) ] || kill -9 $pid; sleep 0.02; done
    wait $pid; got=$?; took=$(((${EPOCHREALTIME/./} - start) / 1000))
    echo "$name: gone after $took ms" >> "$work/times"
    [ $got = 0 ] && [ $took -lt $((most * slower)) ] && ok || bad "$name: exit status $got after $took ms"
}
unwritten() { [ ! -e "$work/$1/data/cards/SLES-99901/card1.mcd" ] && ok || bad "$1: a card in the middle of saving was written"; }
written() { [ "$(tail -c 1 "$work/$1/data/cards/SLES-99901/card1.mcd" 2> /dev/null | od -An -tx1)" = " 00" ] && ok || bad "$1: the card isn't written"; }
{ passed=0 failed=0
stuck healthy 1500 term <<< "50 card
150 hang picture 1"; written healthy
stuck frame 3000 term <<< "50 card
150 hang frame"; written frame; log frame "ended by force"
stuck saving 3000 term <<< "50 card
55 hang frame"; unwritten saving
stuck picture 3000 term <<< "50 hang picture"
stuck sound 3000 term <<< "50 hang sound"
stuck ending 3000 script <<< "50 hang end
51 quit"
# the disk doesn't answer the thread that writes the card
stuck disk 3500 term <<< "40 hang disk
50 card"; written disk
stuck close 4500 script <<< "50 later 1 close
50 hang frame"
stuck button 4500 script <<< "50 later 1 button
50 hang frame"
stuck driver 4500 script <<< "50 later 1 button
50 hang picture"
# this opens the menu if the game is only held up, so it ends one that is frozen for ten seconds
stuck keys 13500 script <<< "50 later 1 keys
50 hang frame"
LP_NO_RAST=true play heldup "$game" 0 <<< "50 later 1 keys
50 hang frame 5
80 window @menu.png
90 quit"
grep -q "force\|told" "$work/heldup/data/log.txt" && bad "a game that was held up is ended" || ok
echo "$passed $failed" > "$work/5.count"; } > "$work/5.log" 2>&1 &
wait # those before are timed

# Several copies share the controllers: three of one model and the keyboard, all used at the same time
model=ff00c23affff0000ffff000000007601
{ passed=0 failed=0
share() { # NAME WHAT-IS-HELD [OPTION...]
    local name=$1 want=$2 got; shift 2
    LP_NO_RAST=true play "$name" "$game" 0 --set link_cable=off "$@" <<'S'
pads 3 alike
20 hold 1:cross
20 hold 2:circle
20 hold 3:square
20 keydown F
26 held
27 release 1:cross
27 release 2:circle
27 release 3:square
27 keyup F
30 shake 1
40 hold 2:select
40 hold 2:circle
50 held
51 release 2:select
51 release 2:circle
60 press 2:circle
80 held
81 later 0 keys
100 held
101 unplug 1
110 plug 1
120 hold 1:cross
126 held
127 release 1:cross
130 unplug 2
140 hold 1:cross
146 held
147 release 1:cross
150 plug 2
160 hold 2:circle
166 held
167 release 2:circle
170 unplug 1
170 unplug 2
180 plug 2
190 hold 2:circle
196 held
197 release 2:circle
200 plug 1
210 hold 1:cross
210 hold 2:circle
216 held
220 quit
S
    got=$(sed -n 's/^held: \([0-9a-f]*\) 0, \(.\).*/\1\2/p' "$work/$name/data/log.txt" | tr '\n' ' ')
    [ "$got" = "$want " ] && ok || bad "$name: $got, not $want"
}
shakes() { local got; got=$(sed -n 's/^script: rumble 32768 0 at .* of //p' "$work/$1/data/log.txt" | tr '\n' ' '); [ "$got" = "$2" ] && ok || bad "$1: shakes $got, not $2"; }
# in the end two are away at once and come back in other sockets: they wait for each other, and keep their order
share all "303g 0m 0g 0m 0m 1g 100g 100g 101g"; shakes all "1 2 3 "
share first "1g 0g 0g 0g 1g 1g 0g 0g 100g" --only-players --player $model=1; shakes first "1 "
share next "100g 0m 0g 0g 0g 0g 100g 0g 1g" --only-players --player "$model#2=1"; shakes next "2 "
share keyboard "200g 0g 0g 0m 0m 0m 0m 0m 0m" --only-players --player keyboard=1; shakes keyboard ""
share nobody "0g 0g 0g 0g 0g 0g 0g 0g 0g" --only-players; shakes nobody ""
"$program" settings > "$work/options.json"; [ "$(json "$work/options.json" '[x["default"] for x in d if x["name"] == "--only-players"]')" = "['off']" ] && ok || bad "settings: no --only-players"
# CONTROLLERS=1: the same order in every copy, also when the system's own changes. Every program on the computer sees these two
if [ -n "$CONTROLLERS" ]; then
    real=030090b00df000000100000001000000
    export SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=0xf00d/0x0001
    coproc pads { exec python3 tests/controllers.py; }
    pad() { local answer; echo "$*" >&"${pads[1]}"; read -r answer <&"${pads[0]}"; sleep 0.5; }
    for each in "early 900" "late 400"; do
        read -r name turns <<< "$each"
        if [ $name = early ]; then pad plug 1 test-9; pad plug 2 test-3; else pad unplug 1; pad unplug 2; pad plug 2 test-3; pad plug 1 test-9; fi
        for n in 1 2; do
            [ $n = 1 ] && id=$real || id="$real#2"
            (LP_NO_RAST=true play "real-$name-$n" "$game" 0 --set link_cable=off --only-players --player "$id=1" <<< "pads 0
$turns quit") &
        done
        sleep 4
    done
    pad unplug 1; pad plug 1 test-5; sleep 1
    exec {pads[1]}>&-; wait
    for name in early late; do
        [ "$(grep "$real.*player 1" "$work/real-$name-1/data/log.txt" | sed 's/.* at //' | sort -u | tr '\n' ' ')" = "test-3 " ] && ok || bad "real-$name-1: another one's controller"
        [ "$(grep "$real.*player 1" "$work/real-$name-2/data/log.txt" | sed 's/.* at //' | sort -u | tr '\n' ' ')" = "test-5 test-9 " ] && ok || bad "real-$name-2: another one's controller"
    done
fi
echo "$passed $failed" > "$work/7.count"; } > "$work/7.log" 2>&1 &
wait

# In a window of another program, on an X11 display that nobody sees
{ passed=0 failed=0
if ! command -v xvfb-run > /dev/null; then echo "no xvfb-run here: a part of a screen isn't tested"
else
    mkdir "$work/part"
    env SDL_VIDEO_DRIVER=x11 xvfb-run -a -s "-screen 0 1920x1080x24" python3 -I tests/part.py "$program" "$work/discs/Test Game (Europe).cue" "$work/part" "$slower" > "$work/part/said" 2>&1
    grep -v '^[0-9]* [0-9]*$' "$work/part/said"
    read -r passed failed <<< "$(tail -n 1 "$work/part/said")"
    [[ $passed$failed =~ ^[0-9]+$ ]] || passed=0 failed=1
fi
echo "$passed $failed" > "$work/8.count"; } > "$work/8.log" 2>&1 &

# On a Wayland desktop that nobody sees and that leaves the window's frame to libdecor: the window opens also when SDL's thread for
# the pointer has read its first event before libdecor looks for it (late.c)
{ passed=0 failed=0
if ! command -v gamescope > /dev/null || ! command -v cc > /dev/null; then echo "no gamescope or no C compiler here: a window on Wayland isn't tested"
elif ! cc -shared -fPIC tests/late.c -o "$work/late.so" -ldl; then bad "tests/late.c doesn't compile"
else
    mkdir "$work/wayland"; echo "10 quit" > "$work/wayland/script"
    # gamescope's own exit status says nothing of the program's
    env -u WAYLAND_DISPLAY timeout -k 5 $((60 * slower)) gamescope --backend headless -W 1280 -H 800 --expose-wayland -- \
        sh -c 'dir=$1; shift; "$@" > "$dir/out" 2> "$dir/err"; echo $? > "$dir/status"' sh "$work/wayland" \
        env -u DISPLAY SDL_VIDEO_DRIVER=wayland SDL_AUDIO_DRIVER=dummy HOME="$work/wayland" PSX_POGUE_DATA="$work/wayland/data" \
        PSX_POGUE_SCRIPT="$work/wayland/script" LATE="$work/wayland/late" timeout -k 5 $((30 * slower)) env LD_PRELOAD="$work/late.so" \
        "$program" launch "$game" --windowed --set renderer=software > "$work/wayland/gamescope.log" 2>&1
    got=$(cat "$work/wayland/status" 2> /dev/null || echo none)
    [ "$got" = 0 ] && ok || bad "wayland: exit status $got, not 0: $(tail -n 3 "$work/wayland/err" "$work/wayland/gamescope.log" 2> /dev/null)"
    [ -s "$work/wayland/late" ] && ok || bad "wayland: nothing was late"
    log wayland "^graphics: .*, wayland$"
fi
echo "$passed $failed" > "$work/9.count"; } > "$work/9.log" 2>&1 &

# Two consoles and a link cable, with a program that checks the port and then swaps rounds of bytes (images.py): yellow while nobody
# is there, green in the rounds, blue while the other one holds cross, red if something is wrong. Two computers are two network namespaces.
# one NAME DISC [OPTION...] < SCRIPT. It stays in the group of processes it is started from, by which two started together know each other
one() {
    local dir=$work/$1 path=$work/discs/$2; shift 2; mkdir -p "$dir"; sed "s#@#$dir/#g" > "$dir/script"
    env SDL_VIDEO_DRIVER=${DRIVER:-offscreen} SDL_AUDIO_DRIVER=dummy HOME="$dir" PSX_POGUE_DATA="$dir/data" PSX_POGUE_SCRIPT="$dir/script" \
        timeout --foreground -k 5 $((${LIMIT:-60} * slower)) "$program" launch "$path" --windowed "$@" > "$dir/out" 2> "$dir/err"
    echo $? > "$dir/status"
}
cable() { # COMMANDS here, then with `there` on the other computer
    unshare --map-current-user --keep-caps -mn bash -c '
    ip link set lo up
    unshare -n sleep '$((170 * slower))' & other=$!
    while [ "$(readlink /proc/$other/ns/net)" = "$(readlink /proc/self/ns/net)" ]; do sleep 0.02; done
    ip link add here type veth peer name there netns $other; ip addr add 10.9.0.1/${BITS:-24} brd + dev here; ip link set here up
    nsenter -t $other -n bash -c "ip link set lo up; ip addr add 10.9.0.2/${BITS:-24} brd + dev there; ip link set there up"
    [ -z "$BITS" ] || { ip route add 10.9.0.2 dev here; nsenter -t $other -n ip route add 10.9.0.1 dev there; }
    there() { nsenter -t $other -n bash -c "$*"; }
    '"$1"'; kill $other' 2> /dev/null
}
paint() { # what a picture shows
    local red green blue; read -r red green blue <<< "$(colour "$work/$1.png" 2> /dev/null)"
    if [ -z "$red" ]; then echo nothing; elif [ "$red" -gt 200 ]; then [ "$green" -gt 200 ] && echo yellow || echo "red, step $(((blue + 8) / 16))"
    elif [ "$green" -gt 150 ]; then echo green; elif [ "$blue" -gt 200 ]; then echo blue; else echo "$red $green $blue"; fi
}
sees() { # with an emulated processor: that they are linked, if they should be
    local got; if [ "$slower" != 1 ]; then [ "$1 $2" != "${1%/*}/1 green" ] || linked "${1%/*}"; return; fi
    got=$(paint "$1"); [ "$got" = "$2" ] && ok || bad "$1 is $got, not $2"
}
linked() { grep -q "link cable: in" "$work/$1/data/log.txt" && ok || bad "$1: not linked"; }
ended() { local got; got=$(cat "$work/$1/status" 2> /dev/null); [ "$got" = "$2" ] && ok || bad "$1: exit status $got, not $2"; }
without() { grep -q "$2" "$work/$1/data/log.txt" && bad "$1: \"$2\" in log.txt" || ok; }
one_by_one() { [ "$slower" = 1 ] || wait; } # an emulated processor has no time for all of them
# nor for drawing, as every picture of a linked game is shown: the logs and the ends count there
[ "$slower" = 1 ] || { export LP_NO_RAST=true; echo "the pictures of linked games aren't looked at"; }
export PSX_POGUE_SLOWER=$((slower > 12 ? 12 : slower))
stop() { local each; for each; do pkill -TERM -P "$each" timeout || stop $(pgrep -P "$each"); done; } # what `one` started, by its shell
ready() { local each; for each; do until grep -qs "UDP port" "$work/$each/data/log.txt" || [ -e "$work/$each/status" ]; do sleep 0.1; done; done; } # or ended
soon() { # NAME: whether NAME-1 and NAME-2 have found each other within 30 seconds, from when both are there
    local i; ready "$1-1" "$1-2"
    for ((i = 0; i < 300 * slower; i++)); do
        grep -qs "link cable: to" "$work/$1-1/data/log.txt" && grep -qs "link cable: to" "$work/$1-2/data/log.txt" && { touch "$work/$1-soon"; break; }; sleep 0.1
    done
}
export -f one stop ready soon; export model work program slower LAN_TEST_TAILSCALE=/nonexistent
disc="cable/Cable Test (Europe).cue" another="cable/Another Test (Europe).cue"; export disc another
{ passed=0 failed=0
if ! unshare --map-current-user --keep-caps -mn true 2> /dev/null; then echo "no network namespaces here: the link cable isn't tested"
else
# one leaves, and another takes its place; no menu holds the game up, and no state is loaded in a match
export meets='fast on
3 linked
200 shot @1.png' stays='fast on
3 linked
200 shot @1.png
210 save 1
220 load 1
230 menu
300 shot @2.png
310 press circle 2
400 shot @3.png
410 alone
700 shot @4.png
701 linked
900 shot @5.png
910 quit'
cable 'one stays "$disc" --set renderer=software <<< "$stays" & a=$!
    there "one leaves \"\$disc\" <<< \"\$meets
250 hold cross
350 release cross
460 quit\"; one follows \"\$disc\" <<< \"\$meets
400 quit\""; wait $a' &
one_by_one
# one crashes; the other one goes on
cable 'one survives "$disc" <<< "$meets
201 alone
500 shot @2.png
510 quit" & a=$!
    there "one crashes \"\$disc\" --set renderer=software <<< \"\$meets
260 crash\""; wait $a' &
one_by_one
# nothing is broadcast, and one knows the other's address
BITS=32 cable 'one named "$disc" --set lan_peers=nowhere.invalid,10.9.0.2 <<< "$meets
210 quit" & a=$!
    there "one called \"\$disc\" <<< \"\$meets
210 quit\""; wait $a' &
one_by_one
# 20 ms each way with some loss
cable 'tc qdisc add dev here root netem delay 20ms 4ms loss 1%; nsenter --keep-caps -t $other -n tc qdisc add dev there root netem delay 20ms 4ms loss 1%
    one far-1 "$disc" <<< "$meets
500 shot @2.png
510 quit" & a=$!
    there "one far-2 \"\$disc\" --set renderer=software <<< \"\$meets
500 shot @2.png
510 quit\""; wait $a' &
one_by_one
# three copies on one computer, one of them for nobody, with another game and one that has the cable switched off
cable 'for n in 1 2 3; do one "three-$n" "$disc" --set renderer=software <<< "fast on
400 shot @1.png
800 shot @2.png
1200 shot @3.png
1210 quit" & p="$p $!"; done
    one other "cable/Another Test (Europe).cue" <<< "fast on
800 shot @1.png
810 quit" & p="$p $!"
    one off "$disc" --set link_cable=off <<< "fast on
400 shot @1.png
410 quit" & p="$p $!"; wait $p' &
one_by_one
# two copies on one computer with a controller each: each one's player is the first of its own console
cable 'one own-1 "$disc" --set renderer=software --only-players --player $model=1 <<< "pads 2 alike
$meets
210 hold 2:cross
280 shot @2.png
290 hold 1:cross
400 shot @3.png
500 quit" & a=$!
    one own-2 "$disc" --set renderer=software --only-players --player "$model#2=1" <<< "pads 2 alike
$meets
210 hold 1:cross
280 shot @2.png
400 shot @3.png
500 quit"; wait $a' &
one_by_one
# two copies started together on each of two computers, and one more by itself: each pair keeps to itself, also when the first of each
# are there long before the second, and when one of a pair has gone
if command -v xvfb-run > /dev/null; then
    # with `one` in it, as xvfb-run's shell doesn't pass functions on
    export pairs="$(declare -f one)"'
    export DRIVER=x11 POGUE_WINDOW_PARENT=$(python3 -Ic "
import ctypes as c
x = c.CDLL(\"libX11.so.6\"); x.XOpenDisplay.restype = c.c_void_p; x.XDefaultRootWindow.argtypes = [c.c_void_p]; x.XDefaultRootWindow.restype = c.c_ulong
print(x.XDefaultRootWindow(x.XOpenDisplay(None)))")
    one pair-$0-1 "$disc" --set renderer=software <<< "fast on
3 linked
60 alone
800 quit" & a=$!
    sleep $((3 * PSX_POGUE_SLOWER)); one pair-$0-2 "$disc" --set renderer=software <<< "fast on
3 linked
200 quit"; wait $a'
    cable 'one pair-none "$disc" --set renderer=software <<< "fast on
999999 quit" & c=$!
    setsid xvfb-run -a bash -c "$pairs" here & a=$!
    there "setsid xvfb-run -a bash -c \"\$pairs\" there"; wait $a; stop $c; wait $c' &
one_by_one
fi
# what comes from strangers does nothing
cable 'python3 -I tests/stranger.py $((40 * slower)) > $work/stranger & s=$!
    for n in 1 2; do one "hostile-$n" "$disc" --set renderer=software <<< "$meets
700 shot @2.png
710 quit" & p="$p $!"; done; wait $p; kill $s; wait $s' &
one_by_one
# nor does what doesn't fit from the other player's. (With glibc's own checks of the memory, where it has them)
cable 'LD_PRELOAD=libc_malloc_debug.so.0 MALLOC_CHECK_=3 one lied-to "$disc" --set renderer=software <<< "fast on
1000 quit" & a=$!
    there "exec python3 -I tests/liar.py $((60 * slower)) > $work/liar" & l=$!
    wait $a; kill $(pgrep -P $l); wait $l' &
one_by_one
# the end is as quick while a console is waited for, and with one there
cable 'one waiting "$disc" --set renderer=software <<< "fast on
400 term"' &
one_by_one
cable 'for n in 1 2; do one "ends-$n" "$disc" --set renderer=software <<< "$meets
210 term" & p="$p $!"; done; wait $p' &
one_by_one
# through WireGuard alone, which broadcasts nothing; and with another network beside it, which is nearer
if command -v wg > /dev/null; then
    tunnels='one=$(wg genkey) two=$(wg genkey)
    tunnel() { ip link add vpn mtu 1280 type wireguard; wg set vpn listen-port 5000 private-key <(echo $1) peer $(wg pubkey <<< $2) allowed-ips 10.66.0.0/24 endpoint $4:5000; ip addr add $3/24 dev vpn; ip link set vpn up; }
    export -f tunnel; tunnel $one $two 10.66.0.1 10.9.0.2; there tunnel $two $one 10.66.0.200 10.9.0.1'
    cable "$tunnels"'; export LAN_TEST_INTERFACES=vpn
    one vpn-1 "$disc" --set renderer=software <<< "$meets
210 quit" & a=$!
    there "one vpn-2 \"\$disc\" --set renderer=software <<< \"\$meets
210 quit\""; wait $a' &
one_by_one
    cable "$tunnels"'; one near-1 "$disc" --set renderer=software --set lan_peers=10.66.0.200 <<< "$meets
210 quit" & a=$!
    there "one near-2 \"\$disc\" --set renderer=software --set lan_peers=10.66.0.1 <<< \"\$meets
210 quit\""; wait $a' &
one_by_one
    # another game has the first port on both computers. By turns the second one is reached after 40 seconds, which is too late
    cable "$tunnels"'; export LAN_TEST_INTERFACES=vpn
    export LIMIT=150; one first-1 "$another" <<< "999999 quit" & a=$!
    there "one first-2 \"\$another\" <<< \"999999 quit\"" & b=$!
    ready first-1 first-2
    LIMIT=60; one second-1 "$disc" --set renderer=software <<< "$meets
210 quit" & c=$!
    there "one second-2 \"\$disc\" --set renderer=software <<< \"\$meets
210 quit\"" & d=$!
    soon second; wait $c $d; stop $a $b; wait $a $b' &
one_by_one
    # a game that has ended had the first port on both: each is alone at the second one
    cable "$tunnels"'; export LAN_TEST_INTERFACES=vpn LIMIT=150
    for n in 1 2; do
        [ $n = 1 ] && at=eval || at=there
        $at "one gone-$n \"\$another\" <<< \"999999 quit\"" & gone=$!
        ready gone-$n
        $at "one left-$n \"\$disc\" --set renderer=software <<< \"\$meets
210 quit\"" & left="$left $!"
        ready left-$n
        stop $gone; wait $gone
    done; soon left; wait $left' &
one_by_one
fi
wait
for name in stays leaves follows survives named called far-1 far-2 three-1 three-2 three-3 other off own-1 own-2 hostile-1 hostile-2 lied-to waiting ends-1 ends-2; do ended $name 0; done
ended crashes 139
if command -v wg > /dev/null; then
    for name in vpn-1 vpn-2; do ended $name 0; sees $name/1 green; done
    grep -hq "to 10.66.0" "$work/vpn-1/data/log.txt" && ok || bad "vpn: not through it"
    for name in near-1 near-2; do
        ended $name 0; sees $name/1 green
        grep "link cable: \(to\|now by\) " "$work/$name/data/log.txt" | tail -n 1 | grep -q " 10\.9\.0\." && ok || bad "$name: not by the nearest way"
    done
    for name in second-1 second-2; do ended $name 0; sees $name/1 green; done
    grep -q "UDP port 45381" "$work/second-1/data/log.txt" && grep -q "UDP port 45381" "$work/second-2/data/log.txt" && ok || bad "second: not the second ports"
    for name in left-1 left-2; do
        ended $name 0; sees $name/1 green; grep -q "UDP port 45381" "$work/$name/data/log.txt" && ok || bad "$name: not the second port"
    done
    for name in second left; do [ -e "$work/$name-soon" ] && ok || bad "$name: found late, or not at all"; done
    # those have each other
    for name in first-1 first-2; do grep "link cable: to" "$work/$name/data/log.txt" | grep -qv "port 45380" && bad "$name: with another game" || ok; done
fi
if command -v xvfb-run > /dev/null; then
    for side in here there; do
        address=10.9.0.1; [ $side = here ] || address=10.9.0.2
        for n in 1 2; do
            [ -e "$work/pair-$side-$n/data/log.txt" ] || { bad "pair-$side-$n: never started"; continue; }
            ended pair-$side-$n 0; [ "$(grep -c "link cable: in" "$work/pair-$side-$n/data/log.txt")" = 1 ] && ok || bad "pair-$side-$n: not in once"
            sed -n "s/.*link cable: to \(.*\), port.*/\1/p" "$work/pair-$side-$n/data/log.txt" | grep -vqE "^(127\.0\.0\.1|${address//./\\.})$" && bad "pair-$side-$n: with the other computer" || ok
        done
    done
    without pair-none "link cable: in"
fi
for name in stays leaves follows survives crashes named called far-1 far-2 hostile-1 hostile-2 ends-1 ends-2; do sees $name/1 green; done
for name in far-1/2 far-2/2 hostile-1/2 hostile-2/2 stays/3 stays/5; do sees $name green; done
for name in own-1/1 own-1/2 own-1/3 own-2/1 own-2/2; do sees $name green; done; sees own-2/3 blue
sees stays/2 blue; sees stays/4 yellow; sees survives/2 yellow; sees other/1 yellow; sees off/1 yellow
[ "$(grep -c "link cable: in" "$work/stays/data/log.txt")" = 2 ] && ok || bad "stays: not in twice"
log stays "state 1: not loaded while the link cable is in"
if [ "$slower" != 1 ]; then # (the third may have its turn, once the first of them has ended)
    [ "$(grep -l "link cable: in" "$work"/three-?/data/log.txt | wc -l)" -ge 2 ] && ok || bad "three: not two of them linked"
else # they don't start at the same moment, so two are linked in one of the pictures at least
    three=$(for n in 1 2 3; do for each in 1 2 3; do paint three-$n/$each; done | sort -u | head -n 1; done | sort | tr '\n' ,)
    [ "$three" = green,green,yellow, ] && ok || bad "three: $three"
fi
read -r met _ _ _ _ _ _ moved _ < "$work/liar"; [ "$met" -gt 1 ] && [ "$moved" -gt 0 ] && ok || bad "lied-to: taken for the other one $met times, $moved messages"
read -r sent _ heard _ < "$work/stranger"; [ "$sent" -gt 1000 ] && [ "$heard" -gt 0 ] && ok || bad "strangers: $sent sent, $heard heard"
without off "link cable"; without other "link cable: in"
for name in stays leaves survives named far-1 far-2 hostile-1 hostile-2; do without $name "went apart"; done
for name in starts software; do [ ! -e "$work/$name/data/log.txt" ] || without $name "link cable"; done
fi
echo "$passed $failed" > "$work/6.count"; } > "$work/6.log" 2>&1 &
wait

"$program" settings > "$work/settings.json" && [ "$(json "$work/settings.json" 'all("default" in x for x in d)')" = True ] && ok || bad settings
"$program" controllers > "$work/controllers.json" && [ "$(json "$work/controllers.json" 'type(d).__name__')" = list ] && ok || bad controllers
after=$(cd "$work/discs" && find . | sort | xargs -d '\n' stat -c '%n %s %Y' | sha256sum)
[ "$before" = "$after" ] && ok || bad "something was written beside the discs"
for n in 1 2 3 4 5 7 8 9 6; do
    cat "$work/$n.log"
    read -r p f < "$work/$n.count" || f=1
    passed=$((passed + p)) failed=$((failed + f))
done
# Several copies side by side: each made-up controller (pads.c) is for one of them
if ! command -v xvfb-run > /dev/null || ! command -v cc > /dev/null; then echo "no xvfb-run or no C compiler here: whose the controllers are isn't tested"
elif ! cc -shared -fPIC -O1 -o "$work/pads.so" tests/pads.c; then bad "tests/pads.c doesn't compile"
else
    mkdir "$work/players"
    env -u VK_DRIVER_FILES SCREEN=1920x1080 timeout -k 5 $((300 * slower)) tests/hidden-desktop.sh x11 env __GLX_VENDOR_LIBRARY_NAME=mesa LIBGL_ALWAYS_SOFTWARE=1 \
        python3 -I tests/players.py "$program" "$game" "$work/players" "$work/pads.so" > "$work/players.log" 2>&1
    grep -v '^[0-9]* [0-9]*$' "$work/players.log"
    read -r good wrong <<< "$(grep '^[0-9]* [0-9]*$' "$work/players.log" || echo "0 1")"
    passed=$((passed + good)) failed=$((failed + wrong))
fi
# The picture of the window and what the desktop knows it by
mkdir -p "$work/icon"
env -u VK_DRIVER_FILES HOME="$work/icon" XDG_CONFIG_HOME="$work/icon" XDG_CACHE_HOME="$work/icon/cache" SDL_AUDIO_DRIVER=dummy PSX_POGUE_DATA="$work/icon/data" \
    timeout -k 5 $((400 * ${slower:-1})) tests/hidden-desktop.sh x11 python3 -I tests/icon.py "$program" launch "$work/discs/Test Game (Europe).cue" --windowed
case $? in 0) ok ;; 77) echo "(not tried: the window's picture or what the desktop knows it by, which needs an X server with xprop and xwininfo)" ;; *) bad "the window's picture or what the desktop knows it by" ;; esac
echo "$passed passed, $failed failed"
[ $failed = 0 ]
