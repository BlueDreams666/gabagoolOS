/* Convolution: the sound through an impulse response (a room, a pair of
 * speakers as each ear hears them), block by block in the frequency
 * domain. See sloppy_conv.c. */
#ifndef SLOPPY_CONV_H
#define SLOPPY_CONV_H

#include <stdbool.h>
#include <stdint.h>

#define SL_CONV_BLOCK 256                /* samples a block; the sound comes out this much later */
#define SL_CONV_MAX_TAPS 8192            /* the longest response taken; a longer one is cut here */

struct sl_conv;

/* A response of taps samples for each of ch channels, ir[c][i]:
 *   1: the same one for the left and the right
 *   2: the left's own, the right's own
 *   4: left to left, left to right, right to left, right to right
 * NULL when there is no memory for it or the numbers make no sense. */
struct sl_conv *sl_conv_new(const float *const *ir, int ch, int taps);
void sl_conv_free(struct sl_conv *c);
/* count samples of each side, in place. What comes out is what went in
 * SL_CONV_BLOCK samples ago, convolved. */
void sl_conv_process(struct sl_conv *c, int32_t *l, int32_t *r, int count);
/* silence in the pipes: after a seek or a new song */
void sl_conv_flush(struct sl_conv *c);
int sl_conv_taps(const struct sl_conv *c);
unsigned sl_conv_bytes(const struct sl_conv *c);   /* the memory it holds */

/* the two inner sums (in assembly on the R1): for the tests */
int64_t sl_conv_dot_re(int64_t acc, const int32_t *x, const int32_t *h, int n);
int64_t sl_conv_dot_im(int64_t acc, const int32_t *x, const int32_t *h, int n);

#endif
