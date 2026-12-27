#!/bin/sh
# Try tscode without the real machine; starts tscode-server on a copy of demo/
# and boots ELKS in a QEMU window, straight into tscode. Needs a built ELKS
# tree in TOPDIR, and ia16-elf-gcc and mfs on the PATH.
set -e
cd "$(dirname "$0")"
: "${TOPDIR:?set TOPDIR to a built ELKS tree}"
make
mkdir -p build/demo
[ -f build/demo/hello.c ] || cp demo/hello.c build/demo/
code=$(python3 -c 'import secrets; print("%06d" % secrets.randbelow(10**6))')
img=build/tscode.img
cp "${IMAGE:-$TOPDIR/image/hd32-minix.img}" $img
mfs $img cp tscode /bin/tscode

# in this copy of the image, tty1 runs the demo instead of asking for a login
cat > build/demo.sh <<T
source /etc/profile
export HOME=/root
cd /root
net start ne0
tscode 10.0.2.2 hello.c $code
echo
echo "To start it again: tscode 10.0.2.2 hello.c $code"
exec /bin/sh
T
mfs $img cat /etc/inittab | sed 's|^t1:.*|t1:1356:respawn:/bin/sh /etc/demo.sh </dev/tty1 >/dev/tty1 2>\&1|' > build/inittab
grep -q demo.sh build/inittab || { echo "run-demo.sh: no tty1 line in the image's /etc/inittab" >&2; exit 1; }
mfs $img rm /etc/inittab
mfs $img cp build/inittab /etc/inittab
mfs $img cp build/demo.sh /etc/demo.sh

./tscode-server -b 127.0.0.1 -c "$code" build/demo &
server=$!
trap 'kill $server; wait $server' EXIT
echo "Files are in build/demo. Closing the QEMU window ends everything."
qemu-system-i386 -accel tcg -machine isapc -cpu 486,tsc -m 8M \
    -nodefaults -vga std -rtc base=utc \
    -netdev user,id=n0 -device ne2k_isa,irq=12,netdev=n0 \
    -drive file=$img,if=ide,format=raw -boot c "$@"
