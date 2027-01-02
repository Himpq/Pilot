#!/usr/bin/env bash
set -euo pipefail
work=$(mktemp -d)
cd "$work"
tar xzf /kernel.tar.gz
cd linux-kernel
echo "a3c03780ff2e87a1c255aec9de582665987c38f19c177f911de9f6ccbfab88c7  .config" | sha256sum -c -
# Use the timeconst header generated from this exact config (no host bc).
sed -i '/bc -q/c\    cat /timeconst.h' Kbuild
kbuild() {
    make -s -j4 ARCH=arm64 CROSS_COMPILE= LOCALVERSION=+ HOSTCFLAGS=-fcommon \
        KCFLAGS="-mno-outline-atomics -fno-pie" "$@"
}
kbuild olddefconfig
kbuild modules_prepare
gadget=drivers/usb/gadget
mkdir "$work/net"
cp "$gadget"/function/{u_ether,f_ecm}.c "$gadget"/legacy/ether.c "$work/net/"
cat > "$work/net/Makefile" <<'KBUILD'
ccflags-y := -I$(srctree)/drivers/usb/gadget -I$(srctree)/drivers/usb/gadget/function -I$(srctree)/drivers/usb/gadget/udc
obj-m := u_ether.o usb_f_ecm.o g_ether.o
usb_f_ecm-y := f_ecm.o
g_ether-y := ether.o
KBUILD
kbuild M="$work/net" modules
cd "$work/net"
for m in *.ko; do
    strip --strip-debug "$m"
    readelf -p .modinfo "$m" | grep 'vermagic='
done
python3 /pilot/modules/sdb/usb/verify.py
bash /pilot/modules/sdb/tests/run_usb_tests.sh
# A host cross build only needs the generated header.
if [[ -z $1 ]]; then
    cp usb_images.h /out/
    exit 0
fi
mkdir -p "$work/sysroot/lib"
for lib in c:6 pthread:0 dl:2; do
    ln -s "/stock-lib/lib${lib%:*}-2.25.so" "$work/sysroot/lib/lib${lib%:*}.so.${lib#*:}"
done
# Keep the camera ABI and metadata checks from the regular SDB build.
cat > "$work/cc" <<'WRAPPER'
#!/bin/sh
exec gcc -isystem /usr/include/aarch64-linux-gnu -isystem /usr/include "$@"
WRAPPER
chmod +x "$work/cc"
source /pilot/modules/sdb/build.sh
PILOT_SYSROOT=$work/sysroot
PILOT_CC=$work/cc
build_one a6700 "$work/$1" "$PWD"
if [[ $2 == all ]]; then
    build_one a7c2 "$work/pilot_sdb_a7c2.so"
    cp "$work/pilot_sdb_a7c2.so" /out/
fi
gcc -std=c11 -O2 -march=armv8-a -mno-outline-atomics -fno-stack-protector \
    -fPIC -fvisibility=hidden -Wall -Wextra -Werror -I. -I/pilot/modules/sdb -I/pilot/patch \
    -shared -nostdlib -Wl,--no-undefined -Wl,-z,noexecstack \
    /pilot/modules/sdb/tests/usb_ecm_probe.c -L"$work/sysroot/lib" \
    -l:libc.so.6 -lgcc -o usb_ecm_probe.so
cp *.ko "$work/$1" usb_ecm_probe.so /out/
