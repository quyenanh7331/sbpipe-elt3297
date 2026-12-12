#!/bin/bash
set -euo pipefail
mkdir -p build results build/driver
cp sbpipe.c Makefile build/driver/
for v in good buggy; do
  opt=
  if [[ $v == buggy ]]; then opt=-DSBPIPE_BUGGY; fi
  make CC=x86_64-linux-gnu-gcc-13 -C /lib/modules/$(uname -r)/build M="$PWD/build/driver" KCFLAGS="$opt -Werror" modules
  cp build/driver/sbpipe.ko build/$v.ko
done
gcc -O2 -static -Wall -Wextra -Werror -pthread test.c -o build/test
