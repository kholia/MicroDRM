/* Adapt the CH32H417 mono DRM xHE-AAC profile to the RP2350 audio ABI. */
#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(enum AVMediaType) == 4 && sizeof(enum AVSampleFormat) == 4,
               "The FFmpeg ABI requires 32-bit enums (-fno-short-enums)");

void *mw_fdk_open(uint8_t *, uint32_t, int);
void mw_fdk_close(void *);
int mw_fdk_decode(void *, uint8_t *, uint32_t, int16_t *, int, int *, int *, int);

enum CodecStep { PACKET = 1, SEND, RECEIVE, PCM, FDK, OPEN_CONFIG, OPEN_ALLOC, OPEN_FFMPEG, OPEN_FDK };
extern void mw_xhe_debug_step(uint32_t step) __attribute__((weak));

static void report_step(enum CodecStep step)
{
    if (mw_xhe_debug_step)
        mw_xhe_debug_step(step);
}

/* The large SBR object belongs in the receiver's PSRAM heap. av_mallocz routes
   through the existing aligned allocator wraps; no CH32 arena is needed. */
void *ffmpeg_stm32_sbr_alloc(size_t size)
{
    return av_mallocz(size);
}

void ffmpeg_stm32_sbr_free(void *state)
{
    av_free(state);
}

/* The mono MCU decoder rejects parametric stereo. Match the CH32 build's
   startup so those VLCs never need to be generated. */
void __wrap_ff_ps_init_common(void) {}

typedef struct {
    const uint8_t *data;
    size_t pos, limit;
    int bad;
} Reader;

typedef struct {
    uint8_t data[256];
    size_t pos;
    int bad;
} Writer;

static unsigned get(Reader *r, unsigned width)
{
    unsigned value = 0;
    if (width > r->limit - r->pos) {
        r->bad = 1;
        return 0;
    }
    while (width--) {
        size_t bit = r->pos++;
        value = (value << 1) | ((r->data[bit / 8] >> (7 - bit % 8)) & 1);
    }
    return value;
}

static unsigned escaped(Reader *r, unsigned a, unsigned b, unsigned c)
{
    unsigned first = get(r, a);
    if (first != (1U << a) - 1)
        return first;
    unsigned second = get(r, b);
    return first + second + (c && second == (1U << b) - 1 ? get(r, c) : 0);
}

static void put(Writer *w, unsigned value, unsigned width)
{
    if (width > sizeof(w->data) * 8 - w->pos) {
        w->bad = 1;
        return;
    }
    while (width) {
        size_t bit = w->pos++;
        w->data[bit / 8] |= ((value >> --width) & 1) << (7 - bit % 8);
    }
}

static void copy_bits(Writer *w, Reader r, size_t begin, size_t end)
{
    r.pos = begin;
    while (r.pos < end)
        put(w, get(&r, 1), 1);
}

/* Same compact type-9 to AOT 42 mapping as Dream's makeDrmAsc. This
   specialized decoder accepts only mono, 4:1 eSBR, without MPS. */
static int drm_asc(const uint8_t *type9, size_t size, Writer *w)
{
    static const unsigned rates[] = {9600, 12000, 16000, 19200, 24000, 32000, 38400, 48000};
    static const unsigned mpeg_indices[] = {15, 9, 8, 15, 6, 5, 15, 3};
    static const unsigned usac_indices[] = {27, 9, 8, 22, 6, 5, 18, 3};
    if (size < 3 || size > 258 || (type9[0] & 0xd8) != 0xc0 || (type9[1] & 0x38))
        return 0;
    Reader r = {type9 + 2, 0, (size - 2) * 8, 0};
    if (get(&r, 2) != 3)
        return 0;
    get(&r, 12); // noise filling and the 3/4/4-bit SBR parameters
    unsigned extra1 = get(&r, 1);
    unsigned extra2 = get(&r, 1);
    if (extra1)
        get(&r, 5);
    if (extra2)
        get(&r, 6);
    size_t primary_end = r.pos;
    unsigned count = escaped(&r, 2, 4, 8);
    size_t start[14], end[14];
    if (r.bad || count > 14)
        return 0;
    for (unsigned i = 0; i < count; ++i) {
        start[i] = r.pos;
        escaped(&r, 4, 8, 16);
        unsigned bytes = escaped(&r, 4, 8, 16);
        if (get(&r, 1))
            escaped(&r, 8, 16, 0);
        get(&r, 1);
        if (r.bad || bytes > (r.limit - r.pos) / 8)
            return 0;
        r.pos += bytes * 8;
        end[i] = r.pos;
    }
    if (get(&r, 1) || r.bad)
        return 0;
    unsigned index = type9[0] & 7;
    put(w, 31, 5);
    put(w, 10, 6);
    put(w, mpeg_indices[index], 4);
    if (mpeg_indices[index] == 15)
        put(w, rates[index], 24);
    put(w, 1, 4);
    put(w, usac_indices[index], 5);
    put(w, 4, 3);
    put(w, 1, 5);
    put(w, count, 4);
    put(w, 0, 3); // single-channel element, tw_mdct = 0
    copy_bits(w, r, 2, primary_end);
    for (unsigned i = 0; i < count; ++i) {
        put(w, 3, 2);
        copy_bits(w, r, start[i], end[i]);
    }
    put(w, 0, 1);
    return w->bad ? 0 : (int)((w->pos + 7) / 8);
}

typedef struct {
    AVCodecContext *context;
    AVFrame *frame;
    AVPacket *packet;
    void *fdk;
    int synthesis_divisor;
    int reset_synthesis;
} Decoder;

int mw_usac_synthesis_divisor(const AVCodecContext *avctx)
{
    const Decoder *d = avctx->opaque;
    return d ? d->synthesis_divisor : 1;
}

int mw_usac_reset_synthesis(const AVCodecContext *avctx)
{
    Decoder *d = avctx->opaque;
    if (!d || !d->reset_synthesis)
        return 0;
    d->reset_synthesis = 0;
    return 1;
}

int mw_xhe_set_synthesis_divisor(void *handle, int divisor)
{
    Decoder *d = handle;
    if (!d->context || (divisor != 1 && divisor != 2 && divisor != 4))
        return 0;
    if (divisor != d->synthesis_divisor) {
        d->reset_synthesis = 1;
        d->synthesis_divisor = divisor;
    }
    return 1;
}

static void close_ffmpeg(Decoder *d)
{
    av_packet_free(&d->packet);
    av_frame_free(&d->frame);
    avcodec_free_context(&d->context);
}

static int open_ffmpeg(Decoder *d, const Writer *asc, int length)
{
    report_step(OPEN_ALLOC);
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
    if (!codec)
        return 0;
    d->context = avcodec_alloc_context3(codec);
    d->frame = av_frame_alloc();
    d->packet = av_packet_alloc();
    if (!d->context || !d->frame || !d->packet)
        return 0;
    d->synthesis_divisor = 1;
    d->context->opaque = d;
    d->context->extradata = av_mallocz(length + AV_INPUT_BUFFER_PADDING_SIZE);
    if (!d->context->extradata)
        return 0;
    memcpy(d->context->extradata, asc->data, length);
    d->context->extradata_size = length;
    report_step(OPEN_FFMPEG);
    return avcodec_open2(d->context, codec, NULL) >= 0;
}

void *receiver_codec_open(uint8_t *config, uint32_t size, int speaker)
{
    report_step(OPEN_ALLOC);
    Decoder *d = calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    Writer asc = {0};
    report_step(OPEN_CONFIG);
    int length = drm_asc(config, size, &asc);
    if (length && open_ffmpeg(d, &asc, length))
        return d;
    close_ffmpeg(d);
    report_step(OPEN_FDK);
    d->fdk = mw_fdk_open(config, size, speaker);
    if (d->fdk)
        return d;
    free(d);
    return NULL;
}

void receiver_codec_close(void *handle)
{
    Decoder *d = handle;
    if (d->fdk)
        mw_fdk_close(d->fdk);
    close_ffmpeg(d);
    free(d);
}

int receiver_codec_decode(void *handle, uint8_t *input, uint32_t size, int16_t *pcm,
                      int capacity, int *channels, int *rate, int speaker_channel)
{
    Decoder *d = handle;
    if (d->fdk) {
        report_step(FDK);
        return mw_fdk_decode(d->fdk, input, size, pcm, capacity, channels, rate, speaker_channel);
    }
    // The MSC deframer has already checked the xHE frame CRC-16.
    report_step(PACKET);
    if (size <= 2 || size > 32768 || av_new_packet(d->packet, size - 2) < 0)
        return 0;
    memcpy(d->packet->data, input, size - 2);
    av_frame_unref(d->frame);
    report_step(SEND);
    int result = avcodec_send_packet(d->context, d->packet);
    av_packet_unref(d->packet);
    report_step(RECEIVE);
    if (result < 0 || avcodec_receive_frame(d->context, d->frame) < 0)
        return 0;
    report_step(PCM);
    const AVFrame *frame = d->frame;
    if (frame->ch_layout.nb_channels != 1 || frame->format != AV_SAMPLE_FMT_FLTP
        || frame->nb_samples <= 0 || frame->nb_samples > capacity || frame->sample_rate <= 0
        || (frame->flags & AV_FRAME_FLAG_CORRUPT)
        || (frame->decode_error_flags & ~FF_DECODE_ERROR_CONCEALMENT_ACTIVE))
        return 0;
    const float *samples = (const float *)frame->extended_data[0];
    for (int i = 0; i < frame->nb_samples; ++i) {
        float x = samples[i] * 32768.0f;
        if (!(x >= -32768.0f)) x = -32768.0f;
        if (x > 32767.0f) x = 32767.0f;
        pcm[i] = (int16_t)x;
    }
    *channels = 1;
    *rate = frame->sample_rate;
    return frame->nb_samples;
}
