#!/bin/bash
# Starts every disc under the folder GAMES and takes pictures of each as start and cross are pressed.
# usage: GAMES=FOLDER tests/all-discs.sh [launch options...]    into build/all/, with results.txt and sheets to look at
# ONLY: a pattern the names must have. JOBS at once (4). Without a window or sound; needs a graphics card, or the pictures are the software renderer's.
cd "$(dirname "$0")/.." || exit 1
games=${GAMES:?a folder with discs} out=$PWD/${OUT:-build/all}
rm -rf "$out"; mkdir -p "$out"
# no way to the real desktop, its D-Bus or its speakers, whatever a driver tries
export XDG_RUNTIME_DIR=$out/.run; mkdir -m 700 "$XDG_RUNTIME_DIR"
export WAYLAND_DISPLAY=/nonexistent DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent PIPEWIRE_REMOTE=none PULSE_SERVER=unix:/nonexistent ALSA_CONFIG_PATH=/nonexistent
unset DISPLAY XAUTHORITY
one() {
    disc=$1; shift
    name=$(basename "${disc%.*}") dir=$out/$(basename "${disc%.*}")
    mkdir -p "$dir"
    # a script's words are parted by spaces, so the pictures go by a link without them
    link=$(mktemp -u "$out/.link-XXXXXX"); ln -s "$dir" "$link"
    {
        echo "fast on"
        echo "700 repeat start 300 16"; echo "850 repeat cross 300 16"
        for n in $(seq 10); do printf '%d shot %s/%02d.png\n' $((n * 550)) "$link" "$n"; done
        echo "5600 quit"
    } > "$dir/script"
    env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy PSX_POGUE_DATA="$dir/data" PSX_POGUE_SCRIPT="$dir/script" \
        nice timeout -k 5 240 ${PSX_POGUE:-dist/psx-pogue} launch "$disc" --windowed "$@" > "$dir/out" 2> "$dir/err"
    status=$?
    rm "$link"
    colours=$(for p in "$dir"/*.png; do identify -format '%k ' "$p"; done 2> /dev/null)
    most=$(tr ' ' '\n' <<< "$colours" | sort -n | tail -1)
    echo "exit $status | colours ${most:-0} | $(grep -c ^error "$dir/data/log.txt") errors | $name" >> "$out/results.txt"
}
export -f one; export out
find "$games" -name '*.cue' | grep -E -- "${ONLY:-.}" | sort | tr '\n' '\0' | xargs -0 -I{} -P "${JOBS:-4}" bash -c 'one "$@"' _ {} "$@"
sort -t'|' -k4 -o "$out/results.txt" "$out/results.txt"
# a row for each disc
i=0
while IFS= read -r dir; do
    montage "$dir"/[0-9]*.png -tile 10x1 -geometry 200x150+1+1 -background '#333' "$out/row-$(printf %02d $i).png" 2> /dev/null; i=$((i + 1))
done < <(find "$out" -mindepth 1 -maxdepth 1 -type d | sort)
for s in 0 1 2 3 4 5 6; do montage $(ls "$out"/row-*.png | sed -n "$((s * 10 + 1)),$((s * 10 + 10))p") -tile 1x -geometry +0+2 -background red "$out/sheet$s.jpg" 2> /dev/null; done
grep -v '^exit 0' "$out/results.txt"; wc -l < "$out/results.txt"
