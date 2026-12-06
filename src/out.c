// the sound card, through miniaudio: the mixer in audio.c fills 44.1 kHz stereo float blocks, this just plays them.
// miniaudio picks the backend (WASAPI, CoreAudio, PulseAudio/ALSA/JACK, ...) and loads it at run time, so the
// build needs no audio libraries or headers. only the low-level device API is compiled in.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

typedef void (*fill_fn)(float *out, unsigned frames);
static fill_fn fill;
static ma_device device;
static int started;

static void on_data(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    (void)d; (void)in;
    fill((float *)out, frames);
}

void out_close(void)
{
    if (started) ma_device_uninit(&device);
    started = 0;
}

int out_open(fill_fn f)
{
    fill = f;
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = 44100;
    cfg.periodSizeInFrames = 1024;
    cfg.periods = 3;
    cfg.dataCallback = on_data;
    if (ma_device_init(NULL, &cfg, &device) != MA_SUCCESS) return 0;
    started = 1;
    if (ma_device_start(&device) != MA_SUCCESS) { out_close(); return 0; }
    return 1;
}
