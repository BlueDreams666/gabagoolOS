/* sloppy_ir.c: WAV files of each kind read as they should be, the ones
 * that are not responses refused with their reason, a response brought to
 * another rate keeps a tone's level, and the level never lets a frequency
 * out louder than it went in. Built alone: run-conv-test.sh. */
#include "../sloppy_ir.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char dir[400];
static const char *path(const char *name) { static char p[500]; snprintf(p, sizeof p, "%s/%s", dir, name); return p; }
static void put32(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
/* frames of ch channels from v[frame * ch + c] (full scale 1.0), as fmt/bits; junk: a chunk before fmt */
static void wav(const char *name, const float *v, int frames, int ch, unsigned rate, int fmt, int bits, bool junk, int cut)
{
    FILE *f = fopen(path(name), "wb");
    assert(f);
    int bytes = bits / 8, data = frames * ch * bytes;
    unsigned char h[44] = "RIFF\0\0\0\0WAVE";
    put32(h + 4, 36 + data + (junk ? 12 : 0));
    fwrite(h, 1, 12, f);
    if (junk) { unsigned char j[12] = "LIST"; put32(j + 4, 3); fwrite(j, 1, 12, f); }   /* odd length: padded */
    unsigned char m[24] = "fmt ";
    put32(m + 4, 16); m[8] = fmt; m[10] = ch; put32(m + 12, rate); put32(m + 16, rate * ch * bytes); m[20] = ch * bytes; m[22] = bits;
    fwrite(m, 1, 24, f);
    unsigned char d[8] = "data";
    put32(d + 4, data);
    fwrite(d, 1, 8, f);
    for (int i = 0; i < frames * ch - cut; i++)
    {
        unsigned char b[4];
        if (fmt == 3) { memcpy(b, &v[i], 4); }
        else
        {
            double s = v[i] * (bits == 16 ? 32768.0 : bits == 24 ? 8388608.0 : 2147483648.0);
            double top = (bits == 16 ? 32767.0 : bits == 24 ? 8388607.0 : 2147483647.0);
            long long q = llround(s > top ? top : s);
            b[0] = q; b[1] = q >> 8; b[2] = q >> 16; b[3] = q >> 24;
        }
        fwrite(b, 1, bytes, f);
    }
    fclose(f);
}
static double tone_gain(struct sl_conv *cv, unsigned rate, double hz, int side)
{
    enum { LEN = 40000 };
    static int32_t l[LEN], r[LEN];
    for (int i = 0; i < LEN; i++) l[i] = r[i] = (int32_t)(sin(2 * M_PI * hz * i / rate) * (1 << 24));
    sl_conv_process(cv, l, r, LEN);
    double e = 0;
    for (int i = 20000; i < LEN; i++) { double v = (side ? r : l)[i] / (double)(1 << 24); e += v * v; }
    return sqrt(e / (LEN - 20000) * 2);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    snprintf(dir, sizeof dir, "%s", argv[1]);
    int why, taps;
    /* each kind of sample: the same four numbers back, and the tail's silence cut */
    {
        float v[64] = { 0.5f, -0.25f, 0.125f, -1.0f };
        static const struct { int fmt, bits; } kinds[] = { { 1, 16 }, { 1, 24 }, { 1, 32 }, { 3, 32 } };
        for (unsigned k = 0; k < 4; k++)
        {
            wav("k.wav", v, 64, 1, 44100, kinds[k].fmt, kinds[k].bits, k & 1, 0);
            struct sl_ir *ir = sl_ir_read(path("k.wav"), &why);
            assert(ir && why == SL_IR_OK && ir->ch == 1 && ir->rate == 44100 && ir->frames == 4);
            for (int i = 0; i < 4; i++) assert(fabsf(ir->s[0][i] - v[i]) < 1e-4f);
            sl_ir_free(ir);
        }
    }
    /* four channels keep their order */
    {
        float v[16] = { 0.1f, 0.2f, 0.3f, 0.4f, 0, 0, 0, 0, -0.1f, -0.2f, -0.3f, -0.4f };
        wav("4.wav", v, 3, 4, 48000, 1, 24, false, 0);
        struct sl_ir *ir = sl_ir_read(path("4.wav"), &why);
        assert(ir && ir->ch == 4 && ir->frames == 3 && ir->rate == 48000);
        for (int c = 0; c < 4; c++) assert(fabsf(ir->s[c][0] - 0.1f * (c + 1)) < 1e-4f && fabsf(ir->s[c][2] + 0.1f * (c + 1)) < 1e-4f);
        sl_ir_free(ir);
    }
    /* the ones that are not responses, each with its reason; nothing is kept */
    {
        float v[30] = { 0.5f };
        FILE *f = fopen(path("no.wav"), "wb"); fputs("this is a text file, not a sound", f); fclose(f);
        assert(!sl_ir_read(path("no.wav"), &why) && why == SL_IR_E_NOTWAV);
        assert(!sl_ir_read(path("missing.wav"), &why) && why == SL_IR_E_OPEN);
        wav("3.wav", v, 10, 3, 44100, 1, 16, false, 0);
        assert(!sl_ir_read(path("3.wav"), &why) && why == SL_IR_E_CHANNELS);
        wav("8.wav", v, 10, 1, 44100, 1, 8, false, 0);
        assert(!sl_ir_read(path("8.wav"), &why) && why == SL_IR_E_FORMAT);
        float z[20] = { 0 };
        wav("z.wav", z, 20, 1, 44100, 1, 16, false, 0);
        assert(!sl_ir_read(path("z.wav"), &why) && why == SL_IR_E_EMPTY);
        wav("e.wav", v, 0, 2, 44100, 1, 16, false, 0);
        assert(!sl_ir_read(path("e.wav"), &why) && why == SL_IR_E_EMPTY);
        /* cut short: what is there is taken */
        float w[8] = { 0.5f, 0.25f, 0.5f, 0.25f, 0.5f, 0.25f, 0.5f, 0.25f };
        wav("cut.wav", w, 4, 2, 44100, 1, 16, false, 3);
        struct sl_ir *ir = sl_ir_read(path("cut.wav"), &why);
        assert(ir && ir->frames == 2);
        sl_ir_free(ir);
        assert(!sl_ir_read(path("no.wav"), NULL));
    }
    /* one sample, however loud in the file: the sound itself comes out, at its own level, at any rate */
    {
        float v[4] = { 4.0f };
        wav("d.wav", v, 1, 1, 48000, 3, 32, false, 0);
        struct sl_ir *ir = sl_ir_read(path("d.wav"), &why);
        assert(ir);
        static const unsigned rates[] = { 48000, 44100, 96000, 22050 };
        for (unsigned k = 0; k < 4; k++)
        {
            struct sl_conv *cv = sl_ir_conv(ir, rates[k], &taps);
            assert(cv && taps >= 1);
            double g = tone_gain(cv, rates[k], 1000, 0), g2 = tone_gain(cv, rates[k], 5000, 1);
            if (fabs(g - 1) > 0.02 || fabs(g2 - 1) > 0.02) { printf("FAIL: a single sample at %u Hz: 1 kHz x%.3f, 5 kHz x%.3f (%d taps)\n", rates[k], g, g2, taps); return 1; }
            sl_conv_free(cv);
        }
        sl_ir_free(ir);
    }
    /* four paths: left to left whole, right to left at half. With both sides playing a tone together the
     * left ear would get 1.5 of it: the level brings that to 1, so each path is 2/3 of what the file said */
    {
        float v[8] = { 1.0f, 0, 0.5f, 1.0f };   /* LL LR RL RR */
        wav("x.wav", v, 1, 4, 44100, 1, 16, false, 0);
        struct sl_ir *ir = sl_ir_read(path("x.wav"), &why);
        struct sl_conv *cv = sl_ir_conv(ir, 44100, &taps);
        assert(ir && cv && taps == 1);
        double gl = tone_gain(cv, 44100, 1000, 0), gr = tone_gain(cv, 44100, 1000, 1);
        if (fabs(gl - 1.0) > 0.01 || fabs(gr - 2.0 / 3) > 0.01) { printf("FAIL: the level: left x%.3f, right x%.3f\n", gl, gr); return 1; }
        sl_conv_free(cv);
        sl_ir_free(ir);
    }
    /* a long one is cut to what the convolver takes; nothing and nonsense give nothing */
    {
        static float v[SL_IR_MAX_FRAMES + 500];
        for (int i = 0; i < SL_IR_MAX_FRAMES + 500; i++) v[i] = (i % 7 - 3) / 30.0f;
        wav("long.wav", v, SL_IR_MAX_FRAMES + 500, 1, 44100, 1, 16, false, 0);
        struct sl_ir *ir = sl_ir_read(path("long.wav"), &why);
        assert(ir && ir->frames == SL_IR_MAX_FRAMES);
        struct sl_conv *cv = sl_ir_conv(ir, 44100, &taps);
        assert(cv && taps == SL_CONV_MAX_TAPS);
        sl_conv_free(cv);
        assert(!sl_ir_conv(NULL, 44100, &taps) && !sl_ir_conv(ir, 0, &taps));
        sl_ir_free(ir);
        sl_ir_free(NULL);
    }
    printf("PASS: ir: 16, 24 and 32 bit and float files of 1, 2 and 4 channels are read, others refused with their reason; "
           "a response at another rate keeps a tone's level; the level lets nothing out louder than it went in.\n");
    return 0;
}
