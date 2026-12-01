#!/usr/bin/env python3
# sloppy_conv_mips.S's two inner sums against the sums themselves: the
# assembled .text runs on eq_mips_test.py's MIPS32r2 interpreter. Also counts
# the instructions a step costs, and checks nothing but v0, v1 and the
# temporaries is touched. Usage: conv_mips_test.py conv_mips.text.bin re_off im_off [cases]
import random, struct, sys
from eq_mips_test import Mips, s32, M32

CODE, X, H, STACK, RET = 0x400000, 0x100000, 0x200000, 0x7ff000, 0xdead0000


def call(code, off, acc, x, h, n):
    m = Mips(code, CODE)
    for i, v in enumerate(x): m.sw(X + 4 * i, v & M32)
    for i, v in enumerate(h): m.sw(H + 4 * i, v & M32)
    saved = {}
    for reg in list(range(16, 24)) + [28, 30]:           # s0-s7, gp, fp
        m.r[reg] = saved[reg] = random.getrandbits(32)
    m.r[4], m.r[5] = acc & M32, (acc >> 32) & M32
    m.r[6], m.r[7] = X, H
    m.r[29], m.r[31] = STACK, RET
    m.sw(STACK + 16, n & M32)
    m.run(CODE + off, RET)
    for reg, v in saved.items(): assert m.r[reg] == v, 'register %d changed' % reg
    assert m.r[29] == STACK
    got = m.r[3] << 32 | m.r[2]
    return (got - (1 << 64) if got >> 63 else got), m.count


def main():
    code = open(sys.argv[1], 'rb').read()
    offs = {'re': int(sys.argv[2], 0), 'im': int(sys.argv[3], 0)}
    cases = int(sys.argv[4]) if len(sys.argv) > 4 else 400
    random.seed(7)
    per = {}
    for c in range(cases):
        n = random.choice([0, 0, 1, 2, 3, 31, 32]) if c % 3 else random.randrange(0, 40)
        big = c % 5 == 0                                  # the edges: the largest numbers there are
        pick = (lambda: random.choice([-2**31, 2**31 - 1, -1, 0, 1])) if big else (lambda: random.randrange(-2**31, 2**31))
        x = [pick() for _ in range(2 * n + 2)]
        h = [pick() for _ in range(2 * n + 2)]
        acc = random.randrange(-2**62, 2**62)
        want = {'re': acc + sum(x[2*k] * h[2*k] - x[2*k+1] * h[2*k+1] for k in range(n)),
                'im': acc + sum(x[2*k] * h[2*k+1] + x[2*k+1] * h[2*k] for k in range(n))}
        for name in ('re', 'im'):
            w = (want[name] + 2**63) % 2**64 - 2**63      # as 64 bits hold it
            got, count = call(code, offs[name], acc, x, h, n)
            assert got == w, '%s: n %d: got %d, want %d' % (name, n, got, w)
            if n == 32: per[name] = count
    step = {k: (v - 9) / 32.0 for k, v in per.items()}
    print('PASS: conv mips: %d cases of each sum match, registers kept; %.1f and %.1f instructions a step'
          % (cases, step.get('re', 0), step.get('im', 0)))


if __name__ == '__main__':
    main()
