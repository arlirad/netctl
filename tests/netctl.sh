#!/bin/sh
# Boot eth/rtl8139/ip as resident modules on a QEMU rtl8139 NIC and check
# netctl plus the SIOCSIF* compatibility ioctls against the same eth0.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
build=${NETCTL_BUILD:-${TMPDIR:-/tmp}/astia-netctl-test}
sysroot=${ASTIA_SYSROOT:-/tmp/astia-zsh-build/sysroot}
crt0=${ASTIA_CRT0:-/tmp/astia-zsh-build/astia/image/crt0.o}
kernel=${ASTIA_KERNEL:-$build/kernel/src/astiakrn_runtime}
base=${ASTIA_INITRD:-$build/kernel/tests/fixtures/boot_initrd.cpio}
qemu=${QEMU:-qemu-system-x86_64}
clang=${CLANG:-clang}
target=x86_64-unknown-elf
resource=$($clang --target=$target -print-resource-dir)
builtins=$resource/lib/linux/libclang_rt.builtins-x86_64.a

if [ -n "${ASTIA_TEST_BUILD:-}" ]; then
    artifact_build=$ASTIA_TEST_BUILD
else
    artifact_build=$build
    if [ ! -f "$artifact_build/CMakeCache.txt" ]; then
        cmake -S "$root" -B "$artifact_build" -DARCH=x86_64 -DPLATFORM=virt \
            -DBOOT=virt -DASTIA_RUNTIME_SKIP_LIFECYCLE=ON -DASTIA_BUILD_TESTS=ON
    fi
    cmake --build "$artifact_build" --target astiakrn_runtime astia_boot_initrd
    kernel=$artifact_build/kernel/src/astiakrn_runtime
    base=$artifact_build/kernel/tests/fixtures/boot_initrd.cpio
fi

for required in "$kernel" "$base" "$sysroot/lib/libastia_libc.a"; do
    test -f "$required" || {
        echo "netctl smoke input missing: $required" >&2
        exit 1
    }
done
test -f "$crt0" || {
    echo "netctl smoke crt0 missing: $crt0" >&2
    exit 1
}

find_built_module() {
    name=$1

    if [ -d "$artifact_build/modules/$name" ]; then
        find "$artifact_build/modules/$name" -name "$name.km" -print -quit 2>/dev/null
    fi
}

build_external_module() {
    name=$1
    var=$2
    repo=

    for base in "$root" "$root/.." "$root/kernel/.."; do
        if [ -d "$base/astiamod-$name" ]; then
            repo=$base/astiamod-$name
            break
        fi
    done

    [ -n "$repo" ] || return 0

    out=$build/external-$name
    kernel_src=${ASTIA_KERNEL_SOURCE_DIR:-$root/kernel}
    eval "env ASTIA_KERNEL_SOURCE_DIR=\"$kernel_src\" ${var}_BUILD=\"$out\" sh \"$repo/build.sh\" >&2"
    printf '%s\n' "$out/$name.km"
}

eth_module=${ASTIA_ETH_KM:-}
rtl_module=${ASTIA_RTL8139_KM:-}
ip_module=${ASTIA_IP_KM:-}

[ -n "$eth_module" ] || eth_module=$(build_external_module eth ETH)
[ -n "$rtl_module" ] || rtl_module=$(build_external_module rtl8139 RTL8139)
[ -n "$ip_module" ] || ip_module=$(build_external_module ip IP)
[ -n "$eth_module" ] || eth_module=$(find_built_module eth)
[ -n "$rtl_module" ] || rtl_module=$(find_built_module rtl8139)
[ -n "$ip_module" ] || ip_module=$(find_built_module ip)

for module in "$eth_module" "$rtl_module" "$ip_module"; do
    test -f "$module" || {
        echo "netctl smoke module missing: $module" >&2
        exit 1
    }
done

rm -rf "$build/root"
mkdir -p "$build/root/mod" "$build/root/bin" "$build/root/sbin" "$build/output"

ASTIA_SYSROOT="$sysroot" ASTIA_CRT0="$crt0" ASTIA_TOOL_BUILD="$build/output" \
    "$root/utils/netctl/build.sh"

common="--target=$target -ffreestanding -fno-builtin -fno-pic -fno-pie \
    -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone"
# shellcheck disable=SC2086
$clang $common -nostdinc -isystem "$resource/include" -isystem "$sysroot/lib/include" -isystem "$sysroot/include" \
    -c "$root/utils/netctl/tests/netctl_smoke.c" -o "$build/netctl_smoke.o"
# shellcheck disable=SC2086
$clang $common -nostdlib -nostartfiles -nodefaultlibs -static -Wl,-no-pie \
    -Wl,-e,_start -Wl,-Ttext-segment=0x40000000 -o "$build/netctl_smoke" \
    "$crt0" "$build/netctl_smoke.o" "$sysroot/lib/libastia_libc.a" "$builtins"

(cd "$build/root" && cpio -idmu --quiet --no-absolute-filenames) <"$base"
cp "$eth_module" "$build/root/mod/eth.km"
cp "$rtl_module" "$build/root/mod/rtl8139.km"
cp "$ip_module" "$build/root/mod/ip.km"
cp "$build/output/bin/"* "$build/root/bin/"
cp "$build/netctl_smoke" "$build/root/sbin/init"
(cd "$build/root" && find . -print | sort |
    cpio -o --format=newc --quiet) >"$build/initrd.cpio"

initrd=$("$root/toolchain/compress-initrd.sh" "$build/initrd.cpio")

log=$build/qemu.log
set +e
timeout 220 "$qemu" -m 128M -kernel "$kernel" -initrd "$initrd" \
    -device rtl8139,netdev=net0 -netdev user,id=net0 \
    -serial "file:$log" \
    -display none \
    -monitor none \
    -device isa-debug-exit \
    -no-reboot
status=$?
set -e

cat "$log"

if [ "$status" -ne 1 ]; then
    echo "netctl smoke: qemu status $status" >&2
    exit 1
fi

for pattern in "NETCTL_SMOKE_OK" "[0-9]+:[[:space:]]+eth0" \
    "[0-9]+:[[:space:]]+lo" "inet:[[:space:]]+127[.]0[.]0[.]1/8" \
    "inet:[[:space:]]+192[.]168[.]1[.]5/24" "via 192[.]168[.]1[.]1" \
    "10[.]10[.]0[.]0/16 via 192[.]168[.]1[.]254 dev eth0" \
    "default via 192[.]168[.]1[.]253 dev eth0" "admin-down" \
    "10[.]11[.]0[.]0/16 dev eth0 metric 100" \
    "10[.]12[.]0[.]0/16 dev eth0 metric 4294967295" \
    "metric: '4294967296' is out of range 0[.][.]4294967295" \
    "metric: '-1' is out of range 0[.][.]4294967295"; do
    if ! grep -qE "$pattern" "$log"; then
        echo "netctl smoke: missing output: $pattern" >&2
        exit 1
    fi
done

lo_line=$(grep -E "[0-9]+:[[:space:]]+lo[[:space:]]+loopback" "$log" |
    head -n 1 | tr -d '\r')

if [ -z "$lo_line" ]; then
    echo "netctl smoke: missing loopback link line" >&2
    exit 1
fi

if printf '%s\n' "$lo_line" | grep -q "00:00:00:00:00:00"; then
    echo "netctl smoke: loopback printed a hardware address: $lo_line" >&2
    exit 1
fi

if ! printf '%s\n' "$lo_line" | grep -qE -- "-$"; then
    echo "netctl smoke: loopback missing no-address placeholder: $lo_line" >&2
    exit 1
fi

echo "netctl smoke: PASS"
