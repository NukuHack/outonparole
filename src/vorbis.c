// ogg decoding for the sample bank (raylib's own copy of stb_vorbis)
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#define STB_VORBIS_NO_STDIO
#include "external/stb_vorbis.c"

// first channel as float, like raylib's LoadWaveSamples did; *rate is the file's sample rate
float *ogg_decode(const unsigned char *blob, int len, int *n, int *rate)
{
    stb_vorbis *v = stb_vorbis_open_memory(blob, len, NULL, NULL);
    if (!v) return NULL;
    stb_vorbis_info info = stb_vorbis_get_info(v);
    int ch = info.channels;
    unsigned frames = stb_vorbis_stream_length_in_samples(v);
    if (ch <= 0 || frames == 0 || frames > INT_MAX / (unsigned)ch / sizeof(float)) {
        stb_vorbis_close(v);
        return NULL;
    }
    short *p = malloc((size_t)frames * ch * sizeof *p);
    float *s = malloc((size_t)frames * sizeof *s);
    if (p && s && stb_vorbis_get_samples_short_interleaved(v, ch, p, (int)frames * ch) == (int)frames) {
        for (unsigned i = 0; i < frames; i++) s[i] = p[i * ch] / 32768.0f;
        *n = (int)frames;
        *rate = (int)info.sample_rate;
    } else {
        free(s);
        s = NULL;
    }
    free(p);
    stb_vorbis_close(v);
    return s;
}
