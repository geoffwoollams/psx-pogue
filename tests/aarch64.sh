#!/bin/bash
# tests/run.sh for dist/aarch64/psx-pogue on an x86-64 computer: qemu-aarch64 (qemu-user, with binfmt) does its instructions one by
# one, with the libraries of docker/aarch64's image and Mesa's software OpenGL. It says that the program is whole and right, and nothing
# about speed, a real graphics card or a real ARM64 processor. Takes up to an hour: once a game shows something, that OpenGL needs seconds
# for each picture there.
# (memory pages are 4 KB in it; it can't be a computer with larger ones)
cd "$(dirname "$0")/.." || exit 1
command -v qemu-aarch64 > /dev/null || { echo "qemu-aarch64 is missing" >&2; exit 2; }
grep -q '^enabled' /proc/sys/fs/binfmt_misc/qemu-aarch64 2> /dev/null || { echo "this computer doesn't start ARM64 programs with qemu-aarch64 (binfmt_misc)" >&2; exit 2; }
root=$PWD/build/aarch64-libraries
if [ ! -e "$root/done" ] || [ build/image-aarch64 -nt "$root/done" ]; then
    rm -rf "${root:?}"; mkdir -p "$root"
    docker run --rm --init --network none -u "$(id -u):$(id -g)" psx-pogue-build-aarch64 tar -C / -c --exclude='*.a' \
        usr/lib/aarch64-linux-gnu usr/aarch64-linux-gnu/lib etc/ld.so.cache etc/ld.so.conf etc/ld.so.conf.d usr/share/glvnd usr/share/drirc.d | tar -C "$root" -x || exit 1
    ln -s usr/lib "$root/lib"
    ln -sf aarch64-linux-gnu/ld-linux-aarch64.so.1 "$root/usr/lib/ld-linux-aarch64.so.1"
    touch "$root/done"
fi
export QEMU_LD_PREFIX=$root LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=3
# none of this computer's graphics cards, whose drivers aren't in there
mkdir -p build/no-cards; export PSX_POGUE_PCI=$PWD/build/no-cards
# qemu writes a crashed program's memory into this folder, and one test crashes it
ulimit -c 0
# and it can't lock a program in
export PSX_POGUE_TWIN_OPEN=1
program=$PWD/dist/aarch64/psx-pogue
PSX_POGUE=$program SLOWER=${SLOWER:-100} exec tests/run.sh
