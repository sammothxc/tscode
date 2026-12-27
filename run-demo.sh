#!/bin/sh
# Try tscode without the real machine; starts tscode-server on a copy of demo/
# and boots ELKS in a QEMU window. Needs a built ELKS tree in TOPDIR, and
# ia16-elf-gcc and mfs on the PATH.
set -e
cd "$(dirname "$0")"
: "${TOPDIR:?set TOPDIR to a built ELKS tree}"
make
mkdir -p build/demo
[ -f build/demo/hello.c ] || cp demo/hello.c build/demo/
cp "${IMAGE:-$TOPDIR/image/hd32-minix.img}" build/tscode.img
mfs build/tscode.img cp tscode /bin/tscode
./tscode-server -b 127.0.0.1 -c 123456 build/demo &
server=$!
trap 'kill $server; wait $server' EXIT
cat <<'T'

In the QEMU window, log in as root, then type:
    net start ne0
    tscode 10.0.2.2 hello.c 123456
Files are in build/demo. Closing the window ends everything.

T
qemu-system-i386 -accel tcg -machine isapc -cpu 486,tsc -m 8M \
    -nodefaults -vga std -rtc base=utc \
    -netdev user,id=n0 -device ne2k_isa,irq=12,netdev=n0 \
    -drive file=build/tscode.img,if=ide,format=raw -boot c "$@"
