#!/bin/sh
# The convolution engine alone (conv_test.c): its output against the plain
# sum, and its cost. Needs only a C compiler.
set -eu
test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/sloppy-conv.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -O2 -Wall -Wextra -Werror -o "$work/conv_test" "$test_dir/conv_test.c" "$test_dir/../sloppy_conv.c" -lm
"$work/conv_test"
${CC:-cc} -O1 -g -fsanitize=address,undefined -o "$work/conv_asan" "$test_dir/conv_test.c" "$test_dir/../sloppy_conv.c" -lm
"$work/conv_asan" | grep -c PASS >/dev/null
echo "PASS: conv: clean under the address and undefined-behaviour checkers."
# the response files (ir_test.c): read, refused, brought to another rate, levelled
mkdir -p "$work/ir"
${CC:-cc} -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -o "$work/ir_test" "$test_dir/ir_test.c" "$test_dir/../sloppy_ir.c" "$test_dir/../sloppy_conv.c" -lm
"$work/ir_test" "$work/ir"
