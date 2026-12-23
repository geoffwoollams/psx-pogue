#!/bin/bash
# tests/sound.sh COMMAND...: with a PipeWire of its own that has one output, to nowhere
d=$(mktemp -d)
export XDG_RUNTIME_DIR=$d PIPEWIRE_RUNTIME_DIR=$d XDG_CONFIG_HOME=$d/c XDG_STATE_HOME=$d/s PULSE_SERVER=unix:$d/pulse/native DBUS_SESSION_BUS_ADDRESS=unix:path=$d/none
unset WAYLAND_DISPLAY DISPLAY
mkdir -p $d/c/pipewire/pipewire.conf.d
cat > $d/c/pipewire/pipewire.conf.d/null.conf <<'C'
context.objects = [ { factory = adapter args = { factory.name = support.null-audio-sink node.name = nowhere media.class = Audio/Sink audio.position = [ FL FR ] audio.rate = 48000 object.linger = true } } ]
C
pipewire > $d/pw.log 2>&1 & a=$!
sleep 1; wireplumber -p policy > $d/wp.log 2>&1 & b=$!
sleep 1; pipewire-pulse > $d/pp.log 2>&1 & c=$!
sleep 2; pactl list short sinks; "$@"; s=$?
kill $c $b $a; wait 2>/dev/null; rm -rf $d; exit $s
