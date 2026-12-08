#!/bin/sh
# Build netctl against the Astia sysroot provided by the libc package.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sysroot=${ASTIA_SYSROOT:-/tmp/astia-zsh-build/sysroot}
crt0=${ASTIA_CRT0:-$sysroot/lib/crt0.o}
clang=${CLANG:-clang}
target=${ASTIA_TARGET:-x86_64-unknown-elf}
out=${ASTIA_TOOL_BUILD:-$root/build}

resource_dir=$($clang --target="$target" -print-resource-dir)
builtins=$resource_dir/lib/linux/libclang_rt.builtins-x86_64.a

mkdir -p "$out/obj" "$out/bin"

$clang --target="$target" -ffreestanding -fno-builtin -fno-pic -fno-pie \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone \
    -nostdinc -isystem "$resource_dir/include" -isystem "$sysroot/lib/include" -isystem "$sysroot/include" \
    -I"$root/src" -c "$root/src/netctl.c" -o "$out/obj/netctl.o"

$clang --target="$target" -ffreestanding -fno-builtin -fno-pic -fno-pie \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone \
    -nostdinc -isystem "$resource_dir/include" -isystem "$sysroot/lib/include" -isystem "$sysroot/include" \
    -nostdlib -nostartfiles -nodefaultlibs -static -Wl,-no-pie -Wl,-e,_start \
    -Wl,-Ttext-segment=0x40000000 -o "$out/bin/netctl" \
    "$crt0" "$out/obj/netctl.o" "$sysroot/lib/libastia_libc.a" "$builtins"

echo "built netctl: $out/bin/netctl"
