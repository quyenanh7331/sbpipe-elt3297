#!/bin/bash
set -euo pipefail
mkdir -p results build/root/{bin,dev,proc,sys,etc}
bash build.sh 2>&1 | tee results/build.log
if grep -iq warning results/build.log; then exit 1; fi
cp /bin/busybox build/root/bin/
cp /etc/os-release build/root/etc/
cp build/{test,good.ko,buggy.ko} init build/root/
chmod +x build/root/init
(cd build/root && find . | cpio -o -H newc > ../ramdisk)
timeout 240 qemu-system-x86_64 -accel "${ACCEL:-tcg}" -cpu max -smp 4 -m 1024 -kernel "${KERNEL:-/boot/vmlinuz-$(uname -r)}" -initrd build/ramdisk -append 'console=ttyS0 quiet panic=1' -display none -serial stdio -no-reboot -nic none >results/serial.log
sed -n '/^TEST_BEGIN$/,/^DMESG_BEGIN$/p' results/serial.log | sed '1d;$d' >results/test.log
sed -n '/^DMESG_BEGIN$/,/^DMESG_END$/p' results/serial.log | sed '1d;$d' >results/dmesg.log
cat results/test.log
grep -q '^DMESG_END$' results/serial.log && grep -q '^FINAL_EXIT_CODE=0$' results/test.log
