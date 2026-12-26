#!/bin/bash
# Build dist/psx-pogue (x86-64) and dist/aarch64/psx-pogue (ARM64) in containers (docker/), so they run on glibc 2.35 and later.
# The source is all here (upstream.txt): only the containers' own packages are downloaded, once.
# usage: scripts/build.sh [--x86_64 | --aarch64] [--fast]    --fast leaves out link-time optimisation, for trying a change
# JOBS=4 for a computer that is busy.
set -euo pipefail
cd "$(dirname "$0")/.."
lto=ON folder=release machines='x86_64 aarch64'
for option; do
    case $option in
        --fast) lto=OFF folder=fast ;;
        --x86_64 | --aarch64) machines=${option#--} ;;
        *) sed -n 2,5p "$0" >&2; exit 2 ;;
    esac
done
jobs=${JOBS:-$(nproc)}
commit() { awk -v name="$1" '$1 == name {print $3}' upstream.txt; }
# each function of SDL in a section of its own too, so that the linker leaves out those nobody uses
sections='-ffunction-sections -fdata-sections'
sdl3=$(commit SDL3)-$({ cat patches/SDL3/*.patch; echo "$sections"; } | sha256sum | cut -c1-12)
swanstation=$(commit swanstation)
version=$(cat VERSION 2>/dev/null || git describe --tags --always --dirty 2>/dev/null || echo dev)
[ -e build/prepared ] && [ -z "$(find patches upstream.txt -newer build/prepared)" ] || scripts/prepare.sh
# an image is made again when its Dockerfile, or the image it starts from, is newer
image() { # NAME FOLDER STAMP OLDER-THAN...
    local name=$1 folder=$2 stamp=$3 each; shift 3
    if docker image inspect "$name" > /dev/null 2>&1 && [ -e "$stamp" ]; then
        for each; do [ "$each" -nt "$stamp" ] && break; each=; done
        [ -n "$each" ] || return 0
    fi
    docker build -q -t "$name" "$folder" > /dev/null && touch "$stamp"
}
image psx-pogue-build docker build/image docker/Dockerfile
mkdir -p dist build/cargo
printf '[source.crates-io]\nreplace-with = "upstream"\n[source.upstream]\ndirectory = "%s"\n' "$PWD/upstream/crates" > build/cargo/config.toml
inside() { # IMAGE COMMANDS
    docker run --rm --init --network none -u "$(id -u):$(id -g)" -e HOME=/tmp -e CARGO_HOME="$PWD/build/cargo" -e CARGO_NET_OFFLINE=true \
        -e CARGO_BUILD_JOBS="$jobs" -e RUSTFLAGS="--remap-path-prefix=$PWD/=" -v "$PWD:$PWD" -v "$PWD/upstream:$PWD/upstream:ro" -w "$PWD" "$1" bash -euo pipefail -c "$2"
}
for machine in $machines; do
    if [ "$machine" = x86_64 ]; then
        name=psx-pogue-build out=build/$folder sdl=build/sdl-$sdl3 program=dist/psx-pogue tool= more= overlay= cpu=x64
    else
        name=psx-pogue-build-aarch64 out=build/$folder-aarch64 sdl=build/sdl-aarch64-$sdl3 program=dist/aarch64/psx-pogue
        tool=aarch64-linux-gnu- more="-DCMAKE_TOOLCHAIN_FILE=$PWD/docker/aarch64/toolchain.cmake" cpu=aarch64
        # cargo keeps what is for another machine somewhere else than pogue-overlay's CMakeLists.txt looks
        overlay=$PWD/$out/cargo/aarch64-unknown-linux-gnu/release/libpogue_overlay.a
        image $name docker/aarch64 build/image-aarch64 docker/aarch64/Dockerfile build/image
    fi
    mkdir -p "$out" "$(dirname "$program")"
    inside $name "
    export PATH=/opt/cargo/bin:\$PATH
    flags='-DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS=-ffile-prefix-map=$PWD/= -DCMAKE_CXX_FLAGS=-ffile-prefix-map=$PWD/= $more'
    # OpenBIOS without a start-up screen, into the place of the one SwanStation brings
    make -s -C build/openbios/openbios -j$jobs PREFIX=mipsel-linux-gnu FORMAT=elf32-tradlittlemips OPENBIOS_SHELL=shell BOOT_MODE=fast \
        > build/openbios.log 2>&1 || { tail -40 build/openbios.log; exit 1; }
    python3 scripts/embed.py build/openbios/openbios/openbios.bin build/swanstation/dep/openbios/openbios.bin.h
    # SDL3, linked in. It opens the desktop's libraries (Wayland, X11, PipeWire...) as it needs them
    if [ ! -e $sdl/done ]; then
        { cmake -S build/SDL3 -B $sdl/build -G Ninja \$flags '-DCMAKE_C_FLAGS=-ffile-prefix-map=$PWD/= $sections' -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
            -DSDL_CAMERA=OFF -DSDL_GPU=OFF -DSDL_RENDER=OFF -DCMAKE_INSTALL_PREFIX=$PWD/$sdl &&
            nice ninja -j $jobs -C $sdl/build install && rm -r $sdl/build && touch $sdl/done; } > build/sdl.log 2>&1 || { tail -40 build/sdl.log; exit 1; }
    fi
    if [ -n '$overlay' ]; then
        CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=${tool}gcc nice cargo build --locked --release --lib --target aarch64-unknown-linux-gnu \
            --manifest-path upstream/pogue-overlay/core/Cargo.toml --target-dir $PWD/$out/cargo
    fi
    cmake -S src -B $out -G Ninja \$flags -DLTO=$lto -DCPU_ARCH=$cpu -USDL3_DIR -DCMAKE_PREFIX_PATH=$PWD/$sdl -DPOGUE_OVERLAY_LIBRARY=$overlay \
        -DSWANSTATION=$PWD/build/swanstation -DSWANSTATION_VERSION=${swanstation:0:9} -DPOGUE_OVERLAY=$PWD/upstream/pogue-overlay \
        -DPSX_POGUE_VERSION=$version > $out/cmake.log 2>&1 || { tail -40 $out/cmake.log; exit 1; }
    nice ninja -j $jobs -C $out psx-pogue
    ${tool}strip -o $program $out/psx-pogue"
    ls -l "$program"
done
