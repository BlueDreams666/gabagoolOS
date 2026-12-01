/* sloppy_conv.c's two inner sums for the R1 (MIPS32): a bin's products over
 * the blocks, kept in HI/LO from the first to the last. The compiler took
 * each product out of HI/LO and added it by hand, seventeen instructions a
 * step; this is nine. tests/run-conv-mips-test.sh runs both against the C
 * on a small interpreter.
 *
 * int64_t sl_conv_dot_re(int64_t acc, const int32_t *x, const int32_t *h, int n)
 *     acc + sum of x[2k] * h[2k] - x[2k+1] * h[2k+1]
 * int64_t sl_conv_dot_im(int64_t acc, const int32_t *x, const int32_t *h, int n)
 *     acc + sum of x[2k] * h[2k+1] + x[2k+1] * h[2k]
 * o32, little endian: acc in a0 (low) and a1, x in a2, h in a3, n at 16(sp);
 * the sum back in v0 (low) and v1. */
#if defined(__mips__)

    .text
    .set    noreorder
    .set    nomacro

    .align  2
    .globl  sl_conv_dot_re
    .ent    sl_conv_dot_re
sl_conv_dot_re:
    lw      $8, 16($29)             /* n */
    mtlo    $4
    blez    $8, 2f
     mthi   $5
    sll     $8, $8, 3
    addu    $8, $6, $8              /* where x ends */
1:  lw      $9, 0($6)
    lw      $10, 0($7)
    lw      $11, 4($6)
    lw      $12, 4($7)
    addiu   $6, $6, 8
    madd    $9, $10
    addiu   $7, $7, 8
    bne     $6, $8, 1b
     msub   $11, $12
2:  mflo    $2
    jr      $31
     mfhi   $3
    .end    sl_conv_dot_re

    .align  2
    .globl  sl_conv_dot_im
    .ent    sl_conv_dot_im
sl_conv_dot_im:
    lw      $8, 16($29)
    mtlo    $4
    blez    $8, 2f
     mthi   $5
    sll     $8, $8, 3
    addu    $8, $6, $8
1:  lw      $9, 0($6)
    lw      $10, 4($7)
    lw      $11, 4($6)
    lw      $12, 0($7)
    addiu   $6, $6, 8
    madd    $9, $10
    addiu   $7, $7, 8
    bne     $6, $8, 1b
     madd   $11, $12
2:  mflo    $2
    jr      $31
     mfhi   $3
    .end    sl_conv_dot_im

#endif
