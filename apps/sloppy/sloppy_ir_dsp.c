/* The convolver's stage in the player's sound chain, after the crossfeed
 * it can stand in for: a response read from a file (sloppy_ir.c) is run
 * over the sound in place (sloppy_conv.c), at whatever rate the sound
 * leaves at; a change of that rate makes the response again from the
 * file's own samples, which are kept for it.
 *
 * The interface's thread hands a new response over and the codec's thread
 * runs it. Rockbox's threads take turns and neither gives its turn away
 * in here, so the one pointer they share needs no lock. */
#include "config.h"
#include "rbcodecconfig.h"
#include "dsp_core.h"
#include "dsp_misc.h"
#include "dsp_proc_entry.h"
#include "sloppy_ir.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void sl_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *sl_net_card_root(void);     /* sloppy_net.c: where the card is in the system's own tree */

static struct sl_ir *ir_file;            /* the file's own samples */
static struct sl_conv *ir_conv;          /* made from them for ir_rate */
static unsigned ir_rate;
static int ir_taps;
static char ir_name[64];
/* what it costs: time spent in the stage against the sound's own length */
static uint64_t ir_ns, ir_frames;
static int ir_cost = -1, ir_cost_said = -1;

static void ir_make(unsigned rate)
{
    struct sl_conv *old = ir_conv;
    ir_conv = NULL;
    sl_conv_free(old);
    ir_rate = rate;
    ir_taps = 0;
    ir_ns = ir_frames = 0;
    ir_cost = ir_cost_said = -1;
    if (!ir_file || !rate) return;
    /* how long the making holds the player: it runs where it is asked for (a pick, a new output rate) */
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    ir_conv = sl_ir_conv(ir_file, rate, &ir_taps);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (!ir_conv) { sl_log("impulse response: no memory for %s at %u Hz", ir_name, rate); return; }
    sl_log("impulse response: %s, %d channel%s at %u Hz in the file: %d samples at %u Hz, %u KB, made in %ld ms",
           ir_name, ir_file->ch, ir_file->ch == 1 ? "" : "s", ir_file->rate, ir_taps, rate, sl_conv_bytes(ir_conv) / 1024,
           (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000));
}

static void ir_process(struct dsp_proc_entry *this, struct dsp_buffer **buf_p)
{
    (void)this;
    struct dsp_buffer *buf = *buf_p;
    struct sl_conv *cv = ir_conv;
    if (!cv || buf->remcount <= 0) return;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    sl_conv_process(cv, buf->p32[0], buf->p32[1], buf->remcount);
    clock_gettime(CLOCK_MONOTONIC, &b);
    ir_ns += (uint64_t)(b.tv_sec - a.tv_sec) * 1000000000ull + (uint64_t)b.tv_nsec - (uint64_t)a.tv_nsec;
    ir_frames += (uint64_t)buf->remcount;
    if (ir_rate && ir_frames >= (uint64_t)ir_rate * 10)   /* every ten seconds of sound */
    {
        ir_cost = (int)(ir_ns * ir_rate / ir_frames / 1000000ull);   /* tenths of a percent of real time */
        ir_ns = ir_frames = 0;
        /* said when it is new or has moved by a quarter: the log is not for a line every ten seconds */
        int d = ir_cost - ir_cost_said;
        if (ir_cost_said < 0 || d * 4 > ir_cost_said || -d * 4 > ir_cost_said)
        {
            ir_cost_said = ir_cost;
            sl_log("impulse response: %d samples at %u Hz take %d.%d%% of real time", ir_taps, ir_rate, ir_cost / 10, ir_cost % 10);
        }
    }
}

static intptr_t ir_configure(struct dsp_proc_entry *this, struct dsp_config *dsp, unsigned int setting, intptr_t value)
{
    switch (setting)
    {
    case DSP_PROC_INIT:
        this->process = ir_process;
        /* Fallthrough */
    case DSP_SET_OUT_FREQUENCY:
        if (dsp_get_output_frequency(dsp) != ir_rate) ir_make(dsp_get_output_frequency(dsp));
        break;
    case DSP_FLUSH:
        sl_conv_flush(ir_conv);
        break;
    case DSP_PROC_NEW_FORMAT:
    {
        /* two sides or nothing: a mono song is two sides by the time it is here, when it is not it is left alone */
        bool active = ((struct sample_format *)value)->num_channels >= 2;
        bool was = dsp_proc_active(dsp, DSP_PROC_CONVOLVER);
        dsp_proc_activate(dsp, DSP_PROC_CONVOLVER, active);
        if (active && !was) sl_conv_flush(ir_conv);
        return active ? PROC_NEW_FORMAT_OK : PROC_NEW_FORMAT_DEACTIVATED;
    }
    }
    return 0;
}

DSP_PROC_DB_ENTRY(
    CONVOLVER,
    ir_configure);

bool sl_ir_active(void) { return ir_conv != NULL; }

void sl_ir_stats(int *taps, int *ch, unsigned *rate, int *cost)
{
    if (taps) *taps = ir_conv ? ir_taps : 0;
    if (ch) *ch = ir_file ? ir_file->ch : 0;
    if (rate) *rate = ir_file ? ir_file->rate : 0;
    if (cost) *cost = ir_conv ? ir_cost : -1;
}

bool sl_ir_use(const char *path, int *why)
{
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    int w = SL_IR_OK;
    /* path is the card's ("/Impulse responses/x.wav"); this file reads with the system's own calls */
    char real[600];
    const char *root = sl_net_card_root();
    if (path && path[0]) snprintf(real, sizeof real, "%s%s", root ? root : "", path);
    struct sl_ir *file = path && path[0] ? sl_ir_read(real, &w) : NULL;
    if (why) *why = w;
    if (path && path[0] && !file) sl_log("impulse response: %s not taken (%d)", path, w);
    /* off first: the stage never runs on a response that is going away */
    dsp_proc_enable(dsp, DSP_PROC_CONVOLVER, false);
    struct sl_ir *old = ir_file;
    ir_file = NULL;
    ir_make(0);
    sl_ir_free(old);
    if (!file) return !(path && path[0]);
    const char *base = strrchr(path, '/');
    snprintf(ir_name, sizeof ir_name, "%s", base ? base + 1 : path);
    ir_file = file;
    ir_make(dsp_get_output_frequency(dsp));
    if (!ir_conv)
    {
        ir_file = NULL;
        sl_ir_free(file);
        if (why) *why = SL_IR_E_MEMORY;
        return false;
    }
    dsp_proc_enable(dsp, DSP_PROC_CONVOLVER, true);
    return true;
}
