/* An impulse response from a WAV file, made ready for sloppy_conv.c at the
 * rate the sound leaves at. See sloppy_ir.c. */
#ifndef SLOPPY_IR_H
#define SLOPPY_IR_H

#include <stdbool.h>
#include <stddef.h>
#include "sloppy_conv.h"

#define SL_IR_MAX_FRAMES 32768           /* of the file, at its own rate: the rest is left out */

struct sl_ir
{
    int ch;                              /* 1, 2 or 4: as sl_conv_new takes them */
    int frames;
    unsigned rate;
    float *s[4];                         /* each channel's samples, full scale 1.0 */
};

/* why a file was not taken */
enum { SL_IR_OK, SL_IR_E_OPEN, SL_IR_E_NOTWAV, SL_IR_E_FORMAT, SL_IR_E_CHANNELS, SL_IR_E_EMPTY, SL_IR_E_MEMORY };

/* reads path; *why says which of the above. NULL when it is not taken */
struct sl_ir *sl_ir_read(const char *path, int *why);
void sl_ir_free(struct sl_ir *ir);
/* the response at out_rate, levelled so that no frequency comes out louder
 * than it went in, as a convolver. *taps: how long it is there. NULL: no memory */
struct sl_conv *sl_ir_conv(const struct sl_ir *ir, unsigned out_rate, int *taps);

/* The stage in the player's sound chain (sloppy_ir_dsp.c; the tests have
 * their own): path NULL or "" turns it off. false: the file was not taken
 * (*why as above), and the stage is off. */
bool sl_ir_use(const char *path, int *why);
bool sl_ir_active(void);
/* what is in use: its length at the output's rate, the file's channels, and
 * the share of real time it took over the last seconds played, in tenths
 * of a percent (-1 before any) */
void sl_ir_stats(int *taps, int *ch, unsigned *rate, int *cost);

#endif
