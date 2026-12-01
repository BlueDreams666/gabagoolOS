/* sloppy_conv.c against the plain sum it stands in for: every sample out
 * is the convolution of what went in, SL_CONV_BLOCK samples late, for one,
 * two and four channel responses of many lengths, fed in uneven pieces.
 * Then how long a minute of sound takes. Built alone: run-conv-test.sh. */
#include "../sloppy_conv.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t seed = 12345;
static float rnd(void) { seed = seed * 1664525u + 1013904223u; return (float)((int32_t)seed >> 8) / 8388608.0f; }

static void one(int ch, int taps, int len)
{
    float *ir[4];
    const float *irc[4];
    for (int c = 0; c < ch; c++)
    {
        ir[c] = malloc((size_t)taps * sizeof(float));
        for (int i = 0; i < taps; i++) ir[c][i] = rnd() * expf(-4.0f * i / taps) / 8;
        irc[c] = ir[c];
    }
    struct sl_conv *cv = sl_conv_new(irc, ch, taps);
    assert(cv && sl_conv_taps(cv) == taps);
    int32_t *l = malloc((size_t)len * 4), *r = malloc((size_t)len * 4), *ol = malloc((size_t)len * 4), *or_ = malloc((size_t)len * 4);
    for (int i = 0; i < len; i++) { l[i] = ol[i] = (int32_t)(rnd() * (1 << 26)); r[i] = or_[i] = (int32_t)(rnd() * (1 << 26)); }
    for (int at = 0; at < len; )          /* uneven pieces, as the player's are */
    {
        int n = 1 + (int)(fabsf(rnd()) * 700);
        if (n > len - at) n = len - at;
        sl_conv_process(cv, l + at, r + at, n);
        at += n;
    }
    /* the paths: one response for both, each side's own, or all four */
    const float *ll = ir[0], *rr = ch == 1 ? ir[0] : ch == 2 ? ir[1] : ir[3], *lr = ch == 4 ? ir[1] : NULL, *rl = ch == 4 ? ir[2] : NULL;
    double worst = 0;
    for (int i = SL_CONV_BLOCK; i < len; i += 7)
    {
        double a = 0, b = 0;
        int n = i - SL_CONV_BLOCK;
        for (int k = 0; k < taps && k <= n; k++)
        {
            a += (double)ol[n - k] * ll[k]; b += (double)or_[n - k] * rr[k];
            if (ch == 4) { b += (double)ol[n - k] * lr[k]; a += (double)or_[n - k] * rl[k]; }
        }
        double e = fabs(a - l[i]); if (e > worst) worst = e;
        e = fabs(b - r[i]); if (e > worst) worst = e;
    }
    for (int i = 0; i < SL_CONV_BLOCK && i < len; i++) assert(!l[i] && !r[i]);   /* nothing before its time */
    /* full scale here is 2^26: off by less than a part in 100,000 of it (16 bits is a part in 65,536) */
    if (worst > (1 << 26) / 100000.0) { printf("FAIL: %d ch, %d taps: off by %.1f\n", ch, taps, worst); exit(1); }
    /* flushed: silence in gives silence out at once */
    sl_conv_flush(cv);
    memset(l, 0, 2048 * 4); memset(r, 0, 2048 * 4);
    sl_conv_process(cv, l, r, len < 2048 ? len : 2048);
    for (int i = 0; i < 2048 && i < len; i++) assert(!l[i] && !r[i]);
    sl_conv_free(cv);
    for (int c = 0; c < ch; c++) free(ir[c]);
    free(l); free(r); free(ol); free(or_);
}

int main(void)
{
    static const int taps[] = { 1, 2, 255, 256, 257, 1000, 4096, 8192 };
    for (unsigned t = 0; t < sizeof taps / sizeof taps[0]; t++)
        for (int ch = 1; ch <= 4; ch *= 2) one(ch, taps[t], 30000);
    /* one sample at full height at the start: the sound itself, a block late */
    {
        float d[1] = { 1.0f };
        const float *ir[1] = { d };
        struct sl_conv *cv = sl_conv_new(ir, 1, 1);
        int32_t l[1000], r[1000];
        for (int i = 0; i < 1000; i++) { l[i] = i * 1000; r[i] = -i * 999; }
        sl_conv_process(cv, l, r, 1000);
        /* whole-number transforms: the same to within a rounding far under what can be heard
         * (full height is 1 << 28; 64 is 132 dB under it) */
        int off = 0;
        for (int i = SL_CONV_BLOCK; i < 1000; i++)
        {
            int e = abs(l[i] - (i - SL_CONV_BLOCK) * 1000); if (e > off) off = e;
            e = abs(r[i] + (i - SL_CONV_BLOCK) * 999); if (e > off) off = e;
        }
        printf("conv: the sound itself comes back within %d of %d\n", off, 1 << 28);
        assert(off <= 64);
        sl_conv_free(cv);
    }
    /* nonsense is refused, a response too long is cut */
    {
        float *big = calloc(SL_CONV_MAX_TAPS + 100, sizeof(float));
        const float *ir[4] = { big, big, big, big };
        assert(!sl_conv_new(ir, 3, 10) && !sl_conv_new(ir, 2, 0) && !sl_conv_new(NULL, 1, 10));
        struct sl_conv *cv = sl_conv_new(ir, 4, SL_CONV_MAX_TAPS + 100);
        assert(cv && sl_conv_taps(cv) == SL_CONV_MAX_TAPS);
        printf("conv: %d taps for both ears of both sides hold %u KB\n", SL_CONV_MAX_TAPS, sl_conv_bytes(cv) / 1024);
        sl_conv_free(cv);
        sl_conv_free(NULL);
        free(big);
    }
    printf("PASS: conv: one, two and four channel responses of 1 to 8192 samples match the plain sum, a block late.\n");
    /* the cost: a minute of 44.1 kHz stereo, on this machine */
    static const int cost[] = { 512, 2048, 4096, 8192 };
    for (unsigned t = 0; t < sizeof cost / sizeof cost[0]; t++)
    {
        float *h = malloc((size_t)cost[t] * sizeof(float));
        for (int i = 0; i < cost[t]; i++) h[i] = rnd() / cost[t];
        const float *ir[4] = { h, h, h, h };
        struct sl_conv *cv = sl_conv_new(ir, 4, cost[t]);
        static int32_t l[4096], r[4096];
        for (int i = 0; i < 4096; i++) l[i] = r[i] = (int32_t)(rnd() * (1 << 26));
        clock_t t0 = clock();
        for (int n = 0; n < 44100 * 60; n += 4096) sl_conv_process(cv, l, r, 4096);
        double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
        printf("conv: %4d taps x 4 paths: a minute of 44.1 kHz in %.3f s here (%.2f%% of one core)\n", cost[t], s, s / 60 * 100);
        sl_conv_free(cv);
        free(h);
    }
    return 0;
}
