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
    timeout $((30 * slower)) "$program" info "$work/discs/$1" > "$work/info.json" 2> /dev/null
    local got; got=$(json "$work/info.json" "$2")
    [ "$got" = "$3" ] && ok || bad "info $1: $2 is $got, not $3"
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
    cut.cue:damaged empty.bin:damaged noise.bin:not-playstation noise.chd:damaged noise.pbp:damaged no-bin.cue:damaged loop.m3u:damaged \
    text.txt:unsupported-image nothing-here.cue:missing; do
    info "odd/${each%:*}" 'd["error"]["code"]' "${each#*:}"
done
command -v chdman > /dev/null && for each in ps2-cd.chd:ps2-disc ps2-dvd.chd:ps2-disc flat.chd:unsupported-image; do
    info "odd/${each%:*}" 'd["error"]["code"]' "${each#*:}"
done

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
wait

"$program" settings > "$work/settings.json" && [ "$(json "$work/settings.json" 'all("default" in x for x in d)')" = True ] && ok || bad settings
"$program" controllers > "$work/controllers.json" && [ "$(json "$work/controllers.json" 'type(d).__name__')" = list ] && ok || bad controllers
after=$(cd "$work/discs" && find . | sort | xargs -d '\n' stat -c '%n %s %Y' | sha256sum)
[ "$before" = "$after" ] && ok || bad "something was written beside the discs"
for n in 1 2 3 4 5; do
    cat "$work/$n.log"
    read -r p f < "$work/$n.count" || f=1
    passed=$((passed + p)) failed=$((failed + f))
done
echo "$passed passed, $failed failed"
[ $failed = 0 ]
