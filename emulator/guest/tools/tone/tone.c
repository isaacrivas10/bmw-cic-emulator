/* tone.c -- plays a tone on one of the car's sound outputs, as its programs do (the car's libasound and io-audio); cic test sound.
 * usage: tone [OUTPUT [HERTZ [SECONDS]]]     default FABNavi 1000 2; prints what the output's settings are */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <sys/asoundlib.h>

extern int snd_pcm_open_name(snd_pcm_t **handle, const char *name, int mode);     /* in the car's library, not in the SDK's */

int main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "FABNavi"; int hz = argc > 2 ? atoi(argv[2]) : 1000, secs = argc > 3 ? atoi(argv[3]) : 2, r, i, v, q, dry = 0;
    int rate = 16000, voices = 1; long n = 0; static short b[8192]; struct timespec a, z;
    snd_pcm_t *h; snd_pcm_channel_params_t p; snd_pcm_channel_setup_t s; snd_pcm_channel_info_t c;
    if ((r = snd_pcm_open_name(&h, name, SND_PCM_OPEN_PLAYBACK)) < 0) { printf("TONE open %s: %s\n", name, snd_strerror(r)); return 1; }
    memset(&c, 0, sizeof c); c.channel = SND_PCM_CHANNEL_PLAYBACK;
    if (!snd_pcm_plugin_info(h, &c)) printf("TONE %s: %d to %d Hz, %d to %d voices, block %d to %d\n", name, c.min_rate, c.max_rate, c.min_voices, c.max_voices, c.min_fragment_size, c.max_fragment_size);
    memset(&p, 0, sizeof p); p.channel = SND_PCM_CHANNEL_PLAYBACK; p.mode = SND_PCM_MODE_BLOCK; p.start_mode = SND_PCM_START_FULL; p.stop_mode = SND_PCM_STOP_STOP;
    p.format.interleave = 1; p.format.format = SND_PCM_SFMT_S16_LE; p.format.rate = rate; p.format.voices = voices;
    p.buf.block.frag_size = 2048; p.buf.block.frags_min = 1; p.buf.block.frags_max = 4;
    if ((r = snd_pcm_plugin_params(h, &p)) < 0) { printf("TONE params: %s\n", snd_strerror(r)); return 1; }
    memset(&s, 0, sizeof s); s.channel = SND_PCM_CHANNEL_PLAYBACK; snd_pcm_plugin_setup(h, &s);
    if ((r = snd_pcm_plugin_prepare(h, SND_PCM_CHANNEL_PLAYBACK)) < 0) { printf("TONE prepare: %s\n", snd_strerror(r)); return 1; }
    v = s.buf.block.frag_size; if (v <= 0 || v > (int)sizeof b) v = 2048;
    clock_gettime(CLOCK_MONOTONIC, &a);
    while (n < (long)rate * secs) {
        for (i = 0; i < v / 2; i++, n++) b[i] = (short)(12000 * sin(6.283185307 * hz * n / rate));
        for (q = 0; q < v; q += r) if ((r = snd_pcm_plugin_write(h, (char *)b + q, v - q)) <= 0) {      /* ran dry: start again, as an app does */
            snd_pcm_channel_status_t t; memset(&t, 0, sizeof t); t.channel = SND_PCM_CHANNEL_PLAYBACK; snd_pcm_plugin_status(h, &t);
            printf("TONE write %d after %ld ms: status %d, underruns %d\n", r, n * 1000 / rate, t.status, t.underrun); r = 0;
            if (++dry > 20 || (t.status != SND_PCM_STATUS_UNDERRUN && t.status != SND_PCM_STATUS_READY) || snd_pcm_plugin_prepare(h, SND_PCM_CHANNEL_PLAYBACK) < 0) return 1;
        }
    }
    snd_pcm_plugin_flush(h, SND_PCM_CHANNEL_PLAYBACK); clock_gettime(CLOCK_MONOTONIC, &z); snd_pcm_close(h);
    printf("TONE played %ld ms, ran dry %d times, in %ld ms\n", n * 1000 / rate, dry, (long)((z.tv_sec - a.tv_sec) * 1000 + (z.tv_nsec - a.tv_nsec) / 1000000));
    return 0;
}
