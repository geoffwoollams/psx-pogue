#!/bin/bash
# Print the licences of everything linked into psx-pogue or built into it: a release's THIRD-PARTY.
# usage: scripts/licences.sh TAG [FOLDER...]    after scripts/build.sh, of build/release and build/release-aarch64 or of others
# Fails if one is missing. Adding a library: a line that shows its licence below, and its folder in "known".
set -euo pipefail
cd "$(dirname "$0")/.."
tag=$1; shift
[ $# -gt 0 ] || set -- build/release build/release-aarch64
swan=upstream/swanstation dep=upstream/swanstation/dep
show() {
    local text; text=$(cat)
    [ -n "$text" ] || { echo "nothing to show for $1" >&2; exit 1; }
    printf '\n======== %s\n\n%s\n' "$1" "$text"
}
comment() { awk '/\/\*/ {on = 1} on {print} /\*\// {if (on) exit}' "$1"; } # a file's first comment
# (one container for all that is asked of it)
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
docker run --rm --init --network none -u "$(id -u):$(id -g)" -v "$PWD:$PWD:ro" -v "$work:/work" -w "$PWD" psx-pogue-build sh -ec '
    cat /usr/share/doc/libzstd1/copyright > /work/zstd && cat /usr/share/doc/libstdc++-11-dev/copyright > /work/libstdc++ && for each; do ninja -C "$each" -t deps; done > /work/deps' sh "$@"

echo "What is in psx-pogue besides its own code, and the licences it comes under. psx-pogue is under the GNU General Public
License, version 3 (LICENSE), as is most of SwanStation, which it is built around. Its own work has an attribution that
must be kept (NOTICE). The source of all of it, as it is built
here, is psx-pogue-source.tar.xz in the same release, and https://github.com/geoffwoollams/psx-pogue at $tag.

It has no BIOS of Sony's in it. The BIOS it has is OpenBIOS, under the MIT licence below. Its authors wrote it from their
own study of a console's BIOS, and say so in its README.md.

The names of games (src/names.txt) are from Redump's lists, which Redump calls \"publicly available information to be used
however people see fit\"."
printf '\n======== SwanStation\n\nBy Connor McLaughlin (Stenzel) and the authors of DuckStation, from before DuckStation changed its
licence, and the authors of libretro since.
https://github.com/libretro/swanstation, under the GNU General Public License, version 3 (LICENSE).\n'
show "OpenBIOS: LICENSE" < upstream/openbios/LICENSE
sed -n '/^```/,/^```/p' upstream/openbios/openbios/charset/README.md | grep -v '^```' | show "OpenBIOS: its fonts"
show "libchdr: LICENSE.txt" < $dep/libchdr/LICENSE.txt
show "lzma: LICENSE" < $dep/libchdr/deps/lzma-25.01/LICENSE
{ comment $dep/libchdr/deps/miniz-3.1.1/miniz.h; comment $dep/libchdr/deps/miniz-3.1.1/miniz.c; } | show "miniz: miniz.h, miniz.c"
show "zstd: copyright" < "$work/zstd"
show "xxHash: LICENSE" < $dep/xxhash/LICENSE
show "xbyak (only in the program for x86-64): COPYRIGHT" < $dep/xbyak/COPYRIGHT
show "vixl (only in the program for ARM64): LICENCE" < $dep/vixl/LICENCE
sed -n '/^This software is available under 2 licenses/,$p' $dep/stb/include/stb_image.h | show "stb: stb_image.h, stb_image_resize.h"
{ echo "glad.c, glad.h: made by glad (https://glad.dav1d.de), in the public domain"; comment $dep/glad/include/khrplatform.h; } |
    show "glad: glad.c, khrplatform.h"
comment $dep/vulkan-loader/include/vulkan/vulkan.h | show "Vulkan headers: vulkan.h"
comment $dep/libretro-common/include/libretro.h | show "libretro-common: libretro.h (and the same in its other files)"
show "SDL3: LICENSE.txt" < upstream/SDL3/LICENSE.txt
show "pogue-overlay: THIRD-PARTY.md" < upstream/pogue-overlay/THIRD-PARTY.md
show "pogue-overlay: COPYING.LIB" < upstream/pogue-overlay/COPYING.LIB
show "pogue-overlay: NOTICE" < upstream/pogue-overlay/NOTICE
show "libstdc++: copyright" < "$work/libstdc++"

# everything that went into the build is shown above
known=' glad libchdr libretro-common openbios stb vixl vulkan-loader xbyak xxhash lzma-25.01 miniz-3.1.1 zstd-1.5.7 '
used=$(grep -oP 'swanstation/dep/(libchdr/deps/)?\K[^/ ]+(?=/)' "$work/deps" | sort -u | grep -vx deps)
[ -n "$used" ]
for d in $used; do [[ $known == *" $d "* ]] || { echo "no licence listed for $d" >&2; exit 1; }; done
# pogue-overlay has the crates' licences
for c in upstream/crates/*/; do
    c=$(basename "$c")
    grep -qF "| ${c%-*} | ${c##*-} |" upstream/pogue-overlay/THIRD-PARTY.md || { echo "no licence listed for the crate $c" >&2; exit 1; }
done
if grep -rIlE 'CC[- ]BY-NC|NonCommercial' upstream >&2; then echo "code under a licence the GPL doesn't allow" >&2; exit 1; fi
