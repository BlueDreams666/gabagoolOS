/* An impulse response from a WAV file: read (16, 24 or 32 bit whole
 * numbers, or 32 bit floats; one, two or four channels), its silent tail
 * cut off, brought to the rate the sound leaves at, and levelled.
 *
 * The level: for each ear, the most that any one frequency can come out
 * at when both sides carry it together is found, and the whole response
 * is turned down (or up) so that this is 1. A sound that fits going in
 * then fits coming out, whatever the file's own loudness was.
 *
 * Nothing here knows of the player: the tests build this file with
 * sloppy_conv.c alone. */
#include "sloppy_ir.h"

#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static unsigned le16(const unsigned char *p) { return p[0] | p[1] << 8; }
static bool read_all(int fd, void *b, size_t n)
{
    size_t got = 0;
    while (got < n)
    {
        ssize_t k = read(fd, (char *)b + got, n - got);
        if (k <= 0) return false;
        got += (size_t)k;
    }
    return true;
}

void sl_ir_free(struct sl_ir *ir)
{
    if (!ir) return;
    for (int c = 0; c < 4; c++) free(ir->s[c]);
    free(ir);
}

struct sl_ir *sl_ir_read(const char *path, int *why)
{
    int w = SL_IR_OK, dummy;
    if (!why) why = &dummy;
    struct sl_ir *ir = NULL;
    unsigned char *raw = NULL;
    int fd = open(path, O_RDONLY);
    if (fd < 0) { *why = SL_IR_E_OPEN; return NULL; }
    unsigned char h[12];
    if (!read_all(fd, h, 12) || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) { w = SL_IR_E_NOTWAV; goto out; }
    unsigned fmt = 0, ch = 0, bits = 0, align = 0;
    uint32_t rate = 0, data = 0;
    bool have_fmt = false, have_data = false;
    while (!have_data)
    {
        unsigned char c[8];
        if (!read_all(fd, c, 8)) break;
        uint32_t len = le32(c + 4);
        if (!memcmp(c, "fmt ", 4))
        {
            unsigned char f[40];
            if (len < 16 || len > sizeof f || !read_all(fd, f, len)) { w = SL_IR_E_NOTWAV; goto out; }
            fmt = le16(f); ch = le16(f + 2); rate = le32(f + 4); align = le16(f + 12); bits = le16(f + 14);
            if (fmt == 0xfffe && len >= 26) fmt = le16(f + 24);   /* the extensible kind: its real format */
            have_fmt = true;
            if (len & 1) lseek(fd, 1, SEEK_CUR);
        }
        else if (!memcmp(c, "data", 4)) { data = len; have_data = true; }
        else if (lseek(fd, (off_t)len + (len & 1), SEEK_CUR) < 0) break;
    }
    if (!have_fmt || !have_data) { w = SL_IR_E_NOTWAV; goto out; }
    if (!((fmt == 1 && (bits == 16 || bits == 24 || bits == 32)) || (fmt == 3 && bits == 32)) ||
        rate < 8000 || rate > 384000 || align != ch * bits / 8)
    { w = SL_IR_E_FORMAT; goto out; }
    if (ch != 1 && ch != 2 && ch != 4) { w = SL_IR_E_CHANNELS; goto out; }
    uint32_t frames = data / align;
    if (frames > SL_IR_MAX_FRAMES) frames = SL_IR_MAX_FRAMES;
    if (!frames) { w = SL_IR_E_EMPTY; goto out; }
    ir = calloc(1, sizeof *ir);
    raw = malloc((size_t)frames * align);
    if (!ir || !raw) { w = SL_IR_E_MEMORY; goto out; }
    for (unsigned c = 0; c < ch; c++)
        if (!(ir->s[c] = malloc((size_t)frames * sizeof(float)))) { w = SL_IR_E_MEMORY; goto out; }
    /* a file cut short: what is there */
    {
        size_t got = 0, want = (size_t)frames * align;
        while (got < want)
        {
            ssize_t k = read(fd, raw + got, want - got);
            if (k <= 0) break;
            got += (size_t)k;
        }
        frames = (uint32_t)(got / align);
        if (!frames) { w = SL_IR_E_EMPTY; goto out; }
    }
    float peak = 0;
    for (uint32_t i = 0; i < frames; i++)
        for (unsigned c = 0; c < ch; c++)
        {
            const unsigned char *p = raw + (size_t)i * align + c * (bits / 8);
            float v;
            if (fmt == 3) { uint32_t u = le32(p); memcpy(&v, &u, 4); if (!(v == v) || v > 1e6f || v < -1e6f) v = 0; }
            else if (bits == 16) v = (float)(int16_t)le16(p) / 32768.0f;
            else if (bits == 24) v = (float)((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) / 8388608.0f;
            else v = (float)(int32_t)le32(p) / 2147483648.0f;
            ir->s[c][i] = v;
            if (fabsf(v) > peak) peak = fabsf(v);
        }
    if (peak <= 0) { w = SL_IR_E_EMPTY; goto out; }
    /* the tail that is 90 dB under the loudest sample says nothing: cut */
    uint32_t last = 0;
    for (uint32_t i = 0; i < frames; i++)
        for (unsigned c = 0; c < ch; c++)
            if (fabsf(ir->s[c][i]) > peak * 3.2e-5f) last = i;
    ir->frames = (int)last + 1;
    ir->ch = (int)ch;
    ir->rate = rate;
out:
    close(fd);
    free(raw);
    *why = w;
    if (w != SL_IR_OK) { sl_ir_free(ir); return NULL; }
    return ir;
}

/* in place, radix 2, n a power of two */
static void fft(float *re, float *im, int n)
{
    for (int i = 1, j = 0; i < n; i++)
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j |= bit;
        if (i < j)
        {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1)
    {
        double a = -2.0 * M_PI / len;
        float wr0 = (float)cos(a), wi0 = (float)sin(a);
        for (int i = 0; i < n; i += len)
        {
            float wr = 1, wi = 0;
            for (int k = 0; k < len / 2; k++)
            {
                int x = i + k, y = x + len / 2;
                float tr = re[y] * wr - im[y] * wi, ti = re[y] * wi + im[y] * wr;
                re[y] = re[x] - tr; im[y] = im[x] - ti;
                re[x] += tr; im[x] += ti;
                float t = wr * wr0 - wi * wi0;
                wi = wr * wi0 + wi * wr0;
                wr = t;
            }
        }
    }
}

/* src at one rate as dst at another: a windowed sinc, 16 crossings a side,
 * its edge at the lower of the two rates' halves. Returns dst's length */
#define IR_ZC 16
static int resample(const float *src, int n, unsigned from, float *dst, int cap, unsigned to)
{
    if (from == to)
    {
        if (n > cap) n = cap;
        memcpy(dst, src, (size_t)n * sizeof(float));
        return n;
    }
    double step = (double)from / to;            /* src samples a dst sample */
    double fc = step > 1 ? 1 / step : 1;         /* the edge, in src's own half rate */
    int out = (int)((double)n / step) + 1;
    if (out > cap) out = cap;
    double half = IR_ZC / fc;
    /* A sine and a cosine for every sample under the sinc was a second and
     * a half of the R1's time for a long response (its floats are slow, its
     * sin() slower). From one sample to the next both angles move by the
     * same step, so each is turned by that step instead: two sines and two
     * cosines an output sample, however far the sinc reaches. */
    const double ds = M_PI * fc, dw = M_PI / half;
    const double rs_c = cos(ds), rs_s = sin(ds), rw_c = cos(dw), rw_s = sin(dw);
    for (int i = 0; i < out; i++)
    {
        double at = i * step, acc = 0;
        int lo = (int)ceil(at - half), hi = (int)floor(at + half);
        if (lo < 0) lo = 0;
        if (hi > n - 1) hi = n - 1;
        double x = ds * (lo - at);
        double sn = sin(x), cs = cos(x);                             /* the sinc's angle */
        double wc = cos(dw * (lo - at)), ws = sin(dw * (lo - at));   /* the window's */
        for (int k = lo; k <= hi; k++, x += ds)
        {
            double s = fabs(x) < 1e-9 ? 1 : sn / x;
            acc += src[k] * s * (0.5 + 0.5 * wc);                    /* Hann, over the sinc's reach */
            double t = sn * rs_c + cs * rs_s;
            cs = cs * rs_c - sn * rs_s; sn = t;
            t = wc * rw_c - ws * rw_s;
            ws = ws * rw_c + wc * rw_s; wc = t;
        }
        dst[i] = (float)(acc * fc);
    }
    return out;
}

struct sl_conv *sl_ir_conv(const struct sl_ir *ir, unsigned out_rate, int *taps)
{
    if (!ir || !ir->frames || !out_rate) return NULL;
    float *d[4] = { NULL, NULL, NULL, NULL };
    const float *dc[4];
    struct sl_conv *cv = NULL;
    float *re = NULL, *im = NULL, *sum = NULL;
    int n = 0;
    for (int c = 0; c < ir->ch; c++)
    {
        if (!(d[c] = malloc(SL_CONV_MAX_TAPS * sizeof(float)))) goto out;
        n = resample(ir->s[c], ir->frames, ir->rate, d[c], SL_CONV_MAX_TAPS, out_rate);
        dc[c] = d[c];
    }
    /* the level: each ear's loudest frequency with both sides playing it together */
    {
        int m = 1;
        while (m < n) m <<= 1;
        m <<= 1;                                 /* finer than the response's own length */
        re = malloc((size_t)m * sizeof(float));
        im = malloc((size_t)m * sizeof(float));
        sum = calloc((size_t)(m / 2 + 1) * 2, sizeof(float));
        if (!re || !im || !sum) goto out;
        /* which ear each channel lands on: as sl_conv_new reads them */
        static const int ear4[4] = { 0, 1, 0, 1 };
        for (int c = 0; c < ir->ch; c++)
        {
            memset(re, 0, (size_t)m * sizeof(float));
            memset(im, 0, (size_t)m * sizeof(float));
            memcpy(re, d[c], (size_t)n * sizeof(float));
            fft(re, im, m);
            for (int ear = 0; ear < 2; ear++)
            {
                if (ir->ch == 4 ? ear4[c] != ear : ir->ch == 2 ? c != ear : false) continue;
                float *s = sum + (size_t)ear * (m / 2 + 1);
                for (int i = 0; i <= m / 2; i++) s[i] += sqrtf(re[i] * re[i] + im[i] * im[i]);
            }
        }
        float peak = 0;
        for (int i = 0; i < (m / 2 + 1) * 2; i++) if (sum[i] > peak) peak = sum[i];
        if (peak > 0)
            for (int c = 0; c < ir->ch; c++)
                for (int i = 0; i < n; i++) d[c][i] /= peak;
    }
    cv = sl_conv_new(dc, ir->ch, n);
    if (cv && taps) *taps = sl_conv_taps(cv);
out:
    for (int c = 0; c < 4; c++) free(d[c]);
    free(re); free(im); free(sum);
    return cv;
}
