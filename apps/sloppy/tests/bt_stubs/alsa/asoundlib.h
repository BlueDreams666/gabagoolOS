/* types, and a PCM that opens or not as the test says (bt_stub_pcm_opens):
 * the route asks ALSA itself when bluealsa-cli lists no PCM */
#ifndef BT_STUB_ASOUNDLIB_H
#define BT_STUB_ASOUNDLIB_H
typedef long snd_pcm_sframes_t;
typedef unsigned long snd_pcm_uframes_t;
typedef struct bt_stub_pcm { int unused; } snd_pcm_t;
#define SND_PCM_STREAM_PLAYBACK 0
#define SND_PCM_NONBLOCK 1
static int bt_stub_pcm_opens, bt_stub_pcm_asked;
static inline int snd_pcm_open(snd_pcm_t **pcm, const char *name, int stream, int mode)
{
    static snd_pcm_t one;
    (void)name; (void)stream; (void)mode;
    bt_stub_pcm_asked++;
    if (!bt_stub_pcm_opens) return -19;   /* -ENODEV */
    *pcm = &one;
    return 0;
}
static inline int snd_pcm_close(snd_pcm_t *pcm) { (void)pcm; return 0; }
static inline const char *snd_strerror(int err) { (void)err; return "No such device"; }
#endif
