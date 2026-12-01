/* Convolution with an impulse response, uniformly partitioned (overlap and
 * save): the response is cut into blocks of SL_CONV_BLOCK samples and each
 * block's spectrum is kept; every block of sound is turned to its spectrum
 * once, multiplied with the response's blocks against the sound's last
 * blocks, and turned back once. The cost grows with the response's length
 * a block at a time, not a sample at a time.
 *
 * Whole numbers all the way once the response is in: floats on the R1 cost
 * some fifty times a multiply (measured: 95 samples took half the
 * processor). Both sides go through one transform, the left as the real
 * part and the right as the imaginary one. No memory is asked for after
 * sl_conv_new, and nothing here knows of the player: the tests build this
 * file alone. */
#include "sloppy_conv.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define B SL_CONV_BLOCK
#define N (2 * B)                        /* the transform's size */
#define BINS (B + 1)                     /* a real signal's spectrum: the rest mirrors it */
#define IN_MAX ((1 << 30) - 1)           /* a sample past this is held here: the transform's room */
/* the loops the sound runs through: for speed, where the player is built for size */
#if defined(__GNUC__) && !defined(__clang__)
#define HOT __attribute__((optimize("O2")))
#else
#define HOT
#endif

struct sl_conv
{
    int taps, parts, paths;
    int in_to[4], out_of[4];             /* each path: from which side, to which */
    int hq;                              /* the response's spectra are kept times 2^hq */
    int32_t *h;                          /* paths x BINS x parts x 2: the response's spectra, a bin's blocks together */
    int32_t *x;                          /* 2 sides x BINS x parts x 2: the sound's last spectra, the same way */
    int head;                            /* the newest of them */
    int32_t in[2][N];                    /* the block before, then the one filling */
    int32_t out[2][B];                   /* the block that leaves as the next comes in */
    int pos;
    int32_t re[N], im[N];                /* the transform's own room */
    int32_t y[2][BINS * 2];              /* each side's spectrum on its way out */
    int32_t cs[N / 2], sn[N / 2];        /* times 2^31 */
    unsigned short rev[N];
};

static void swap_rev(const struct sl_conv *c, int32_t *re, int32_t *im)
{
    for (int i = 0; i < N; i++)
    {
        int j = c->rev[i];
        if (i < j)
        {
            int32_t t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
}

/* in place, radix 2, halved at every step: what comes out is the spectrum
 * over N, and nothing grows on the way */
HOT static void fft_fwd(const struct sl_conv *c, int32_t *re, int32_t *im)
{
    swap_rev(c, re, im);
    for (int len = 2, step = N / 2; len <= N; len <<= 1, step >>= 1)
        for (int i = 0; i < N; i += len)
            for (int k = 0, w = 0; k < len / 2; k++, w += step)
            {
                /* 32 by 32 into 64, one multiply each: a 64-bit factor made three of every one */
                int32_t wr = c->cs[w], wi = -c->sn[w];
                int a = i + k, b = a + len / 2;
                int32_t tr = (int32_t)(((int64_t)re[b] * wr - (int64_t)im[b] * wi + 0x80000000LL) >> 32);
                int32_t ti = (int32_t)(((int64_t)re[b] * wi + (int64_t)im[b] * wr + 0x80000000LL) >> 32);
                int32_t ar = re[a] >> 1, ai = im[a] >> 1;
                re[b] = ar - tr; im[b] = ai - ti;
                re[a] = ar + tr; im[a] = ai + ti;
            }
}

/* back again, not scaled: with fft_fwd's halving the two make a round trip */
HOT static void fft_inv(const struct sl_conv *c, int32_t *re, int32_t *im)
{
    swap_rev(c, re, im);
    for (int len = 2, step = N / 2; len <= N; len <<= 1, step >>= 1)
        for (int i = 0; i < N; i += len)
            for (int k = 0, w = 0; k < len / 2; k++, w += step)
            {
                int32_t wr = c->cs[w], wi = c->sn[w];
                int a = i + k, b = a + len / 2;
                int32_t tr = (int32_t)(((int64_t)re[b] * wr - (int64_t)im[b] * wi + 0x40000000LL) >> 31);
                int32_t ti = (int32_t)(((int64_t)re[b] * wi + (int64_t)im[b] * wr + 0x40000000LL) >> 31);
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
            }
}

/* the response's own spectra, once, in doubles */
static void dft(const struct sl_conv *c, const double *cs, const double *sn, double *re, double *im)
{
    for (int i = 0; i < N; i++)
    {
        int j = c->rev[i];
        if (i < j)
        {
            double t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2, step = N / 2; len <= N; len <<= 1, step >>= 1)
        for (int i = 0; i < N; i += len)
            for (int k = 0, w = 0; k < len / 2; k++, w += step)
            {
                double wr = cs[w], wi = -sn[w];
                int a = i + k, b = a + len / 2;
                double tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
            }
}

struct sl_conv *sl_conv_new(const float *const *ir, int ch, int taps)
{
    if (!ir || (ch != 1 && ch != 2 && ch != 4) || taps < 1) return NULL;
    if (taps > SL_CONV_MAX_TAPS) taps = SL_CONV_MAX_TAPS;
    struct sl_conv *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->taps = taps;
    c->parts = (taps + B - 1) / B;
    c->paths = ch == 4 ? 4 : 2;
    /* which side feeds each path, and which side it lands on */
    static const int from4[4] = { 0, 0, 1, 1 }, to4[4] = { 0, 1, 0, 1 };
    for (int p = 0; p < c->paths; p++)
    {
        c->in_to[p] = ch == 4 ? from4[p] : p;
        c->out_of[p] = ch == 4 ? to4[p] : p;
    }
    size_t all = (size_t)BINS * c->parts * 2;
    c->h = calloc((size_t)c->paths * all, sizeof(int32_t));
    c->x = calloc((size_t)2 * all, sizeof(int32_t));
    /* the spectra in doubles first: their size says how they are kept */
    double *tmp = malloc(((size_t)c->paths * all + 3 * N) * sizeof(double));
    if (!c->h || !c->x || !tmp) { free(tmp); sl_conv_free(c); return NULL; }
    double *hd = tmp, *cs = hd + (size_t)c->paths * all, *sn = cs + N / 2, *re = sn + N / 2, *im = re + N;
    for (int i = 0; i < N / 2; i++)
    {
        cs[i] = cos(2.0 * M_PI * i / N);
        sn[i] = sin(2.0 * M_PI * i / N);
        double a = cs[i] * 2147483648.0, b = sn[i] * 2147483648.0;
        c->cs[i] = a >= 2147483647.0 ? INT32_MAX : (int32_t)lrint(a);
        c->sn[i] = b >= 2147483647.0 ? INT32_MAX : (int32_t)lrint(b);
    }
    for (int i = 0; i < N; i++)
    {
        int j = 0;
        for (int b = 1, v = i; b < N; b <<= 1, v >>= 1) j = (j << 1) | (v & 1);
        c->rev[i] = (unsigned short)j;
    }
    double top = 0;
    for (int p = 0; p < c->paths; p++)
    {
        const float *src = ir[ch == 1 ? 0 : p];
        for (int k = 0; k < c->parts; k++)
        {
            int at = k * B, n = taps - at < B ? taps - at : B;
            for (int i = 0; i < N; i++) { re[i] = i < n ? (double)src[at + i] : 0.0; im[i] = 0.0; }
            dft(c, cs, sn, re, im);
            for (int i = 0; i < BINS; i++)
            {
                double *h = hd + (((size_t)p * BINS + i) * c->parts + k) * 2;
                h[0] = re[i]; h[1] = im[i];
                if (fabs(re[i]) > top) top = fabs(re[i]);
                if (fabs(im[i]) > top) top = fabs(im[i]);
            }
        }
    }
    /* the largest just under 2^28: room for a sum of many, and 28 bits of the response */
    int e = 0;
    if (top > 0) (void)frexp(top, &e);
    c->hq = 28 - e;
    if (c->hq > 40) c->hq = 40;
    if (c->hq < 1) c->hq = 1;
    double scale = ldexp(1.0, c->hq);
    for (size_t i = 0; i < (size_t)c->paths * all; i++)
    {
        double v = hd[i] * scale;
        c->h[i] = v >= 2147483647.0 ? INT32_MAX : v <= -2147483647.0 ? -INT32_MAX : (int32_t)lrint(v);
    }
    free(tmp);
    return c;
}

void sl_conv_free(struct sl_conv *c)
{
    if (!c) return;
    free(c->h);
    free(c->x);
    free(c);
}

void sl_conv_flush(struct sl_conv *c)
{
    if (!c) return;
    memset(c->x, 0, (size_t)2 * BINS * c->parts * 2 * sizeof(int32_t));
    memset(c->in, 0, sizeof c->in);
    memset(c->out, 0, sizeof c->out);
    c->pos = 0;
    c->head = 0;
}

int sl_conv_taps(const struct sl_conv *c) { return c ? c->taps : 0; }
unsigned sl_conv_bytes(const struct sl_conv *c)
{
    return c ? (unsigned)(sizeof *c + (size_t)(c->paths + 2) * c->parts * BINS * 2 * sizeof(int32_t)) : 0;
}

/* The sum of a bin's products over the blocks, its real part and then its
 * imaginary one, each in a loop of its own: one running 64-bit sum is what
 * the R1's multiply-and-add keeps in its own register; two at once went
 * through the stack on every product. Not static: the tests call them. */
#if defined(__mips__) && !defined(SL_CONV_PLAIN)
/* sloppy_conv_mips.S: the same two sums, the running sum never leaving HI/LO */
int64_t sl_conv_dot_re(int64_t acc, const int32_t *x, const int32_t *h, int n);
int64_t sl_conv_dot_im(int64_t acc, const int32_t *x, const int32_t *h, int n);
#else
int64_t sl_conv_dot_re(int64_t acc, const int32_t *x, const int32_t *h, int n)
{
    for (; n > 0; n--, x += 2, h += 2)
    {
        acc += (int64_t)x[0] * h[0];
        acc -= (int64_t)x[1] * h[1];
    }
    return acc;
}
int64_t sl_conv_dot_im(int64_t acc, const int32_t *x, const int32_t *h, int n)
{
    for (; n > 0; n--, x += 2, h += 2)
    {
        acc += (int64_t)x[0] * h[1];
        acc += (int64_t)x[1] * h[0];
    }
    return acc;
}
#endif

/* a block of each side is in: the block that leaves next */
HOT static void block(struct sl_conv *c)
{
    const int parts = c->parts;
    c->head = c->head ? c->head - 1 : parts - 1;
    const int head = c->head;
    /* both sides at once: the left real, the right imaginary; each side's
     * own spectrum is then half the sum, or the difference, with the mirror bin */
    memcpy(c->re, c->in[0], sizeof c->re);
    memcpy(c->im, c->in[1], sizeof c->im);
    fft_fwd(c, c->re, c->im);
    for (int i = 0; i < BINS; i++)
    {
        int m = (N - i) & (N - 1);
        int32_t zr = c->re[i] >> 1, zi = c->im[i] >> 1, mr = c->re[m] >> 1, mi = c->im[m] >> 1;
        int32_t *xl = c->x + ((size_t)i * parts + head) * 2;
        int32_t *xr = c->x + (((size_t)BINS + i) * parts + head) * 2;
        xl[0] = zr + mr; xl[1] = zi - mi;
        xr[0] = zi + mi; xr[1] = mr - zr;
    }
    for (int s = 0; s < 2; s++)
        memcpy(c->in[s], c->in[s] + B, B * sizeof(int32_t));   /* this block is the one before, next time */
    const int64_t half = (int64_t)1 << (c->hq - 1);
    for (int o = 0; o < 2; o++)
        for (int i = 0; i < BINS; i++)
        {
            int64_t ar = 0, ai = 0;
            for (int p = 0; p < c->paths; p++)
            {
                if (c->out_of[p] != o) continue;
                const int32_t *x = c->x + ((size_t)c->in_to[p] * BINS + i) * parts * 2;
                const int32_t *h = c->h + ((size_t)p * BINS + i) * parts * 2;
                /* the response's block k against the sound k blocks ago: from the newest on, then around */
                const int32_t *xa = x + (size_t)head * 2;
                int first = parts - head;
                ar = sl_conv_dot_re(ar, xa, h, first);
                ai = sl_conv_dot_im(ai, xa, h, first);
                h += (size_t)first * 2;
                ar = sl_conv_dot_re(ar, x, h, head);
                ai = sl_conv_dot_im(ai, x, h, head);
            }
            c->y[o][2 * i] = (int32_t)((ar + half) >> c->hq);
            c->y[o][2 * i + 1] = (int32_t)((ai + half) >> c->hq);
        }
    /* back in one transform too: left plus i times right, the mirror bins from the same numbers */
    for (int i = 0; i < BINS; i++)
    {
        int32_t lr = c->y[0][2 * i], li = c->y[0][2 * i + 1], rr = c->y[1][2 * i], ri = c->y[1][2 * i + 1];
        c->re[i] = lr - ri; c->im[i] = li + rr;
        if (i > 0 && i < B) { c->re[N - i] = lr + ri; c->im[N - i] = rr - li; }
    }
    fft_inv(c, c->re, c->im);
    memcpy(c->out[0], c->re + B, B * sizeof(int32_t));     /* the first half wraps around: thrown away */
    memcpy(c->out[1], c->im + B, B * sizeof(int32_t));
}

static inline int32_t held(int32_t v) { return v > IN_MAX ? IN_MAX : v < -IN_MAX ? -IN_MAX : v; }

void sl_conv_process(struct sl_conv *c, int32_t *l, int32_t *r, int count)
{
    if (!c) return;
    for (int i = 0; i < count; i++)
    {
        int32_t a = held(l[i]), b = held(r[i]);
        l[i] = c->out[0][c->pos];
        r[i] = c->out[1][c->pos];
        c->in[0][B + c->pos] = a;
        c->in[1][B + c->pos] = b;
        if (++c->pos == B) { block(c); c->pos = 0; }
    }
}
