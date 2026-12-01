#!/bin/sh
# sloppy_conv_mips.S's inner sums against the sums themselves (conv_mips_test.py).
# Needs the R1 cross toolchain, so on the Mac it runs itself in the r1build VM,
# which mounts this folder at the same path. Usage: run-conv-mips-test.sh [cases]
set -eu
test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
G=${R1_CROSS:-$HOME/rb/rbdev/bin/mipsel-rockbox-linux-gnu-}
if [ ! -x "${G}gcc" ]; then
    lima=${LIMACTL:-$HOME/tools/lima/bin/limactl}
    exec "$lima" shell r1build -- sh "$test_dir/run-conv-mips-test.sh" "$@"
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/sloppy-conv-mips.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
# the asm as the R1 build assembles it
"${G}gcc" -march=mips32r2 -mhard-float -mno-mips16 -fPIC -Umips -c "$test_dir/../sloppy_conv_mips.S" -o "$work/conv_mips.o"
if "${G}readelf" -rW "$work/conv_mips.o" | grep -q "Relocation section '.rel.text'"; then
    echo 'sloppy_conv_mips.o has relocations; the interpreter runs .text as is' >&2
    exit 1
fi
"${G}objcopy" -O binary -j .text "$work/conv_mips.o" "$work/conv_mips.bin"
re=$("${G}nm" "$work/conv_mips.o" | awk '$3 == "sl_conv_dot_re" { print "0x" $1 }')
im=$("${G}nm" "$work/conv_mips.o" | awk '$3 == "sl_conv_dot_im" { print "0x" $1 }')
cd "$test_dir" && python3 conv_mips_test.py "$work/conv_mips.bin" "$re" "$im" "$@"
