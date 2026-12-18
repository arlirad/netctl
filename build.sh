#!/bin/sh
# Build netctl against the Astia sysroot provided by the libc package.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sysroot=${ASTIA_SYSROOT:-/tmp/astia-zsh-build/sysroot}
crt0=${ASTIA_CRT0:-$sysroot/lib/crt0.o}
clang=${CLANG:-clang}
arch=${ASTIA_ARCH:-x86_64}
case "$arch" in
    x86_64)
        target=${ASTIA_TARGET:-x86_64-unknown-elf}
        arch_flags=-mno-red-zone
        builtins_glob=libclang_rt.builtins-x86_64.a
        link_flags=
        base_flag="-Wl,-Ttext-segment=0x40000000"
        ;;
    aarch64)
        target=${ASTIA_TARGET:-aarch64-unknown-elf}
        arch_flags="-mno-outline-atomics -mstrict-align"
        builtins_glob=libclang_rt.builtins-aarch64.a
        link_flags=-fuse-ld=lld
        base_flag="-Wl,--image-base=0x50000000"
        ;;
    armv7)
        target=${ASTIA_TARGET:-armv7-linux-gnueabihf}
        arch_flags="-march=armv7-a -marm -mfloat-abi=soft"
        builtins_glob=libgcc.a
        link_flags=-fuse-ld=lld
        base_flag=
        ;;
    mips64)
        target=${ASTIA_TARGET:-mips64-linux-gnuabi64}
        arch_flags="-march=mips64r2 -mabi=64 -mbig-endian"
        builtins_glob=libclang_rt.builtins-mips64.a
        link_flags=-fuse-ld=lld
        base_flag="-Wl,--image-base=0x00400000"
        ;;
    *) echo "netctl: unknown ASTIA_ARCH '$arch'" >&2; exit 1 ;;
esac

out=${ASTIA_TOOL_BUILD:-$root/build}

resource_dir=$($clang --target="$target" -print-resource-dir)
builtins=${ASTIA_BUILTINS:-$(find "$resource_dir" -name "$builtins_glob" -print -quit 2>/dev/null || true)}
if [ -z "$builtins" ] && [ "$arch" = aarch64 ]; then
    builtins=$(aarch64-linux-gnu-gcc -print-libgcc-file-name)
fi
if [ -z "$builtins" ] && [ "$arch" = armv7 ] && command -v arm-none-eabi-gcc >/dev/null 2>&1; then
    builtins=$(arm-none-eabi-gcc -print-libgcc-file-name)
fi
if [ -z "$builtins" ] && [ "$arch" = mips64 ]; then
    echo "netctl: ASTIA_BUILTINS is required for mips64 (soft-float helpers)" >&2
    exit 1
fi

mkdir -p "$out/obj" "$out/bin"

$clang --target="$target" -ffreestanding -fno-builtin -fno-pic -fno-pie \
    -fno-stack-protector -fno-asynchronous-unwind-tables $arch_flags \
    -nostdinc -isystem "$resource_dir/include" -isystem "$sysroot/lib/include" \
    -I"$root/src" -c "$root/src/netctl.c" -o "$out/obj/netctl.o"

$clang $link_flags --target="$target" -ffreestanding -fno-builtin -fno-pic -fno-pie \
    -fno-stack-protector -fno-asynchronous-unwind-tables $arch_flags \
    -nostdinc -isystem "$resource_dir/include" -isystem "$sysroot/lib/include" \
    -nostdlib -nostartfiles -nodefaultlibs -static -Wl,-no-pie -Wl,-e,_start \
    $base_flag -o "$out/bin/netctl" \
    "$crt0" "$out/obj/netctl.o" "$sysroot/lib/libastia_libc.a" "$builtins"

echo "built netctl: $out/bin/netctl"
