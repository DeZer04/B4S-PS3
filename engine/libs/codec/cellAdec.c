/*
 * ps3recomp - cellAdec HLE implementation
 *
 * Audio decoder. Accepts AU data and delivers AUDONE + PCMOUT callbacks.
 * AC3 decodes through FFmpeg loaded at run time (PS3RECOMP_FFMPEG_RUNTIME,
 * ffmpeg_runtime.c, the loader cellVdec uses) into interleaved big-endian
 * float PCM, one 1536-sample frame per AU in the stream's own channels.
 * B4S: ATRAC3plus (ATRACX) decodes through it too, 2048 samples an AU, in the
 * channels and word size cellAdecStartSeq's CellAdecParamAtracX asks for
 * (Sengoku Basara 4's movies: stereo and 5.1 tracks out of cellDmux, each AU
 * with its 8-byte ATS header).
 * Every other codec, and AC3/ATRACX when FFmpeg is absent or PS3RECOMP_FFMPEG=0,
 * delivers silence of the codec's frame size.
 */

#include "cellAdec.h"
#include <stdio.h>
#include <stdlib.h>   /* getenv -- an implicit decl returns int, truncating the pointer */
#include <string.h>
#include "../../runtime/ppu/ppu_memory.h"   /* vm_write*: guest EA -> host, byte-swapped */
#include "../../runtime/ppu/ppu_context.h" /* g_active_ctx -> the guest lr */
#include "../guest_struct.h"   /* GUEST_EA, guest_struct_load/store */
#include "ps3emu/guest_call.h" /* g_ps3_guest_caller -- cbFunc is a GUEST OPD */
#include "../../runtime/memory/vm.h"     /* VM_HLE_INJECT_BASE */
#include "ps3emu/log_first.h"
#include "ffmpeg_runtime.h"   /* PS3FFmpeg; empty without PS3RECOMP_FFMPEG_RUNTIME */

/* CellAdecPcmItem as the guest reads it, from RPCS3 Modules/cellAdec.h:339.
 * ps1_netemu copies the whole thing out with six 8-byte loads from offsets
 * 0x00..0x28 (at 0x000ED964), and that copy is what confirms these offsets
 * rather than a guess about padding: auInfo lands at 0x18, not 0x14, because it
 * contains a u64. The block must be 0x30 readable GUEST bytes. */
#define PCMITEM_PCM_HANDLE   0x00u
#define PCMITEM_STATUS       0x04u
#define PCMITEM_START_ADDR   0x08u
#define PCMITEM_SIZE         0x0Cu
#define PCMITEM_BSI_INFO     0x10u
#define PCMITEM_AU_START     0x18u
#define PCMITEM_AU_SIZE      0x1Cu
#define PCMITEM_AU_PTS_HI    0x20u
#define PCMITEM_AU_PTS_LO    0x24u
#define PCMITEM_AU_USERDATA  0x28u
#define PCMITEM_BYTES        0x30u

/* PCM per AU, float (4 bytes a sample), interleaved.
 *  - AC3: one A/52 frame is 1536 samples (6 blocks of 256) in the frame's own
 *    channels (acmod + LFE from its header: 6 for a 5.1 track). A movie
 *    player that sizes its ring as channels x 4 bytes a sample and takes each
 *    AU's PCM size from bsiInfo+0x14 needs the block to be the real frame:
 *    1024 stereo samples (8 KB) fed its 5.1 mixer a third of the audio an AU
 *    stands for.
 *  - the other codecs: 1024 stereo float samples of silence, the ATRAC3 frame
 *    the first title on this stub (codecType 5) decodes. */
#define ADEC_PCM_SAMPLES  1024u
#define ADEC_PCM_BYTES    (ADEC_PCM_SAMPLES * 2u * 4u)
#define ADEC_AC3_SAMPLES  1536u
/* B4S: ATRAC3plus (ATRACX) frames are 2048 samples. */
#define ADEC_ATX_SAMPLES  2048u
#define ADEC_IS_ATX(t) ((t) == CELL_ADEC_TYPE_ATRACX || \
                        ((t) >= CELL_ADEC_TYPE_ATRACX_2CH && (t) <= CELL_ADEC_TYPE_ATRACX_8CH))
/* The largest block one AU produces here: an ATRAC3plus frame in 7.1 as float
 * (an AC3 frame in 7.1 is 48 KB). It is the whole 64 KB PCM window a handle has. */
#define ADEC_PCM_MAX_BYTES (ADEC_ATX_SAMPLES * 8u * 4u)

/* Guest-visible scratch, in the HLE inject window rather than from the guest's
 * own heap. Taking 8 KB out of that heap in cellAdecOpen stalled the title
 * before it even reached cellAdecStartSeq -- ps1_netemu allocates its own
 * buffers from the same bump allocator, and perturbing it is not worth it for
 * two fixed-size blocks whose lifetime is the whole process.
 *
 * +0x40000 is clear of everything else in the window: labels +0x0000, control
 * +0x2000, callback +0x2F00, the offset tables +0x3000/+0x5000, and sys_rsx's
 * device/driver-info/reports pages at +0x30000/+0x31000/+0x38000. */
#define ADEC_SCRATCH_BASE   (VM_HLE_INJECT_BASE + 0x40000u)
#define ADEC_SCRATCH_STRIDE 0x4000u
#define ADEC_ITEM_EA(h)     (ADEC_SCRATCH_BASE + (u32)(h) * ADEC_SCRATCH_STRIDE)
/* The PCM block is up to 64 KB (ADEC_PCM_MAX_BYTES), more than the 16 KB
 * stride holds, so it lives in its own 64 KB per handle at +0x80000..+0xC0000,
 * past cellVdec's pic items at +0x50000. */
#define ADEC_PCM_EA(h)      (VM_HLE_INJECT_BASE + 0x80000u + (u32)(h) * 0x10000u)
/* The codec info block the PcmItem's bsiInfo points to, in the gap between
 * the 0x30-byte item and the PCM buffer. */
#define ADEC_BSI_EA(h)      (ADEC_ITEM_EA(h) + 0x40u)
#define ADEC_BSI_BYTES      0x40u

/* ---------------------------------------------------------------------------
 * Internal state
 * -----------------------------------------------------------------------*/
#define MAX_ADEC 4

typedef struct {
    int in_use;
    u32 codecType;
    u32 cbFunc;         /* guest EA of the callback's OPD */
    u32 cbArg;          /* guest EA handed back to it     */
    int seqStarted;
    u32 itemEa;         /* guest EA of the 0x30-byte CellAdecPcmItem */
    u32 pcmEa;          /* guest EA of the PCM buffer it points at    */
    int hasPcm;
    u32 pcmBytes;       /* size of the PCM block at pcmEa */
    u32 auCount;        /* total AUs decoded */
    void* ff;           /* AdecFf: the libavcodec decoder, or NULL */
    u8* au;             /* host copy of the AU being decoded */
    u32 auCap;
    /* B4S: ATRACX output, from StartSeq's CellAdecParamAtracX */
    u32 atxCfg;         /* ch_config_idx (used when an AU has no ATS header) */
    u32 atxNbytes;      /* frame bytes, likewise */
    u32 atxNchOut;      /* channels out (0: the stream's) */
    u32 atxWord;        /* bw_pcm: 0x84 float, 0x02 16-bit, 0x03/0x04 32-bit words */
} AdecSlot;

static AdecSlot s_adec[MAX_ADEC];

/* ---------------------------------------------------------------------------
 * AC3 frame header: the frame's channel count (A/52 5.4.2), for the size of
 * the silent block when there is no decoder. 0 when it is not an AC3 frame.
 * -----------------------------------------------------------------------*/
static u32 adec_ac3_channels(const u8* f, u32 n)
{
    static const u8 nfchans[8] = { 2, 1, 2, 3, 3, 4, 4, 5 };
    if (!f || n < 8 || f[0] != 0x0B || f[1] != 0x77) return 0;
    if ((f[5] >> 3) > 10) return 0;          /* bsid > 10: E-AC3, not parsed */
    u32 bits = ((u32)f[6] << 8) | f[7];      /* acmod(3) [cmixlev surmixlev dsurmod] lfeon */
    u32 acmod = bits >> 13;
    int pos = 3;
    if ((acmod & 1u) && acmod != 1u) pos += 2;   /* cmixlev */
    if (acmod & 4u) pos += 2;                    /* surmixlev */
    if (acmod == 2u) pos += 2;                   /* dsurmod */
    return nfchans[acmod] + ((bits >> (15 - pos)) & 1u);
}

/* ---------------------------------------------------------------------------
 * libavcodec back end (AC3, ATRAC3plus)
 * -----------------------------------------------------------------------*/

/* B4S: ATRAC3plus, from the ATS header the PAMF demuxer leaves on each AU
 * (0F D0, then 3 bits sample rate, 3 bits channel configuration, 10 bits
 * frame size / 8 - 1) or from CellAdecParamAtracX. Configuration index ->
 * channels, rate index -> Hz. */
static const u8  k_atx_channels[8] = { 0, 1, 2, 3, 4, 6, 7, 8 };
static const u32 k_atx_rate[8] = { 32000, 44100, 48000, 88200, 96000, 0, 0, 0 };

/* Bytes a sample word takes for CellAdecParamAtracX.bw_pcm. */
static u32 adec_atx_word_bytes(u32 bw) { return bw == 0x02u ? 2u : 4u; }

#ifdef PS3RECOMP_FFMPEG_RUNTIME

typedef struct AdecFf {
    const PS3FFmpeg* ff;
    u32 codecType;
    const AVCodec* codec;
    AVCodecContext* ctx;   /* ATRACX: opened on the first AU, again when the format changes */
    AVPacket* pkt;
    AVFrame* frame;
    u8* buf;            /* the AU plus FFmpeg's zeroed input padding */
    u32 bufCap;
    u32* pcm;           /* big-endian sample words, ADEC_PCM_MAX_BYTES */
    int atxChannels;    /* the format ctx was opened for (ATRACX) */
    u32 atxBlock;
} AdecFf;

static void adec_ff_close(void* p)
{
    AdecFf* d = (AdecFf*)p;
    if (!d) return;
    if (d->ctx) d->ff->avcodec_free_context(&d->ctx);
    if (d->pkt) d->ff->av_packet_free(&d->pkt);
    if (d->frame) d->ff->av_frame_free(&d->frame);
    free(d->buf);
    free(d->pcm);
    free(d);
}

static void* adec_ff_open(u32 codec_type)
{
    if (codec_type != CELL_ADEC_TYPE_AC3 && !ADEC_IS_ATX(codec_type)) return NULL;
    const PS3FFmpeg* ff = ps3_ffmpeg_get();
    if (!ff) return NULL;
    const int atx = ADEC_IS_ATX(codec_type);
    const char* name = atx ? "ATRAC3plus" : "AC3";
    const AVCodec* codec = ff->avcodec_find_decoder(atx ? AV_CODEC_ID_ATRAC3P : AV_CODEC_ID_AC3);
    if (!codec) {
        printf("[cellAdec] libavcodec has no %s decoder; silence\n", name);
        return NULL;
    }
    AdecFf* d = (AdecFf*)calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->ff = ff;
    d->codecType = codec_type;
    d->codec = codec;
    d->ctx = atx ? NULL : ff->avcodec_alloc_context3(codec);
    d->pkt = ff->av_packet_alloc();
    d->frame = ff->av_frame_alloc();
    d->pcm = (u32*)malloc(ADEC_PCM_MAX_BYTES);
    if ((!atx && !d->ctx) || !d->pkt || !d->frame || !d->pcm ||
        (!atx && ff->avcodec_open2(d->ctx, codec, NULL) < 0)) {
        printf("[cellAdec] could not open the libavcodec %s decoder; silence\n", name);
        adec_ff_close(d);
        return NULL;
    }
    return d;
}

static void adec_ff_flush(void* p)
{
    AdecFf* d = (AdecFf*)p;
    if (d && d->ctx) d->ff->avcodec_flush_buffers(d->ctx);
}

/* (Re)open the ATRAC3plus decoder for a stream format: it needs the channel
 * count and the frame size (block_align) before it opens. */
static int adec_atx_reopen(AdecFf* d, int channels, u32 block, u32 rate)
{
    const PS3FFmpeg* ff = d->ff;
    if (d->ctx) ff->avcodec_free_context(&d->ctx);
    d->atxChannels = 0;
    d->ctx = ff->avcodec_alloc_context3(d->codec);
    if (!d->ctx) return -1;
    d->ctx->ch_layout.order = AV_CHANNEL_ORDER_UNSPEC;
    d->ctx->ch_layout.nb_channels = channels;
    d->ctx->block_align = (int)block;
    d->ctx->sample_rate = (int)rate;
    if (ff->avcodec_open2(d->ctx, d->codec, NULL) < 0) {
        printf("[cellAdec] could not open the ATRAC3plus decoder for %d ch, %u-byte frames\n", channels, block);
        ff->avcodec_free_context(&d->ctx);
        return -1;
    }
    d->atxChannels = channels;
    d->atxBlock = block;
    printf("[cellAdec] ATRAC3plus through libavcodec: %d ch, %u Hz, %u-byte frames\n", channels, rate, block);
    return 0;
}

static float adec_ff_sample(const AVFrame* f, int ch, int c, int s)
{
    const u8* const* x = (const u8* const*)f->extended_data;
    switch (f->format) {
    case AV_SAMPLE_FMT_FLTP: return ((const float*)x[c])[s];
    case AV_SAMPLE_FMT_FLT:  return ((const float*)x[0])[s * ch + c];
    case AV_SAMPLE_FMT_S16P: return ((const int16_t*)x[c])[s] * (1.0f / 32768.0f);
    case AV_SAMPLE_FMT_S16:  return ((const int16_t*)x[0])[s * ch + c] * (1.0f / 32768.0f);
    case AV_SAMPLE_FMT_S32P: return (float)((const int32_t*)x[c])[s] * (1.0f / 2147483648.0f);
    case AV_SAMPLE_FMT_S32:  return (float)((const int32_t*)x[0])[s * ch + c] * (1.0f / 2147483648.0f);
    default:                 return 0.0f;
    }
}

/* Decode one AU and store its PCM at guest dst as interleaved big-endian
 * float, frame after frame. Returns the bytes stored (0: nothing came out);
 * *channels gets the last frame's channel count. */
static u32 adec_ff_decode(void* p, const u8* au, u32 size, u32 dst, u32* channels)
{
    AdecFf* d = (AdecFf*)p;
    const PS3FFmpeg* ff = d->ff;
    if (size + AV_INPUT_BUFFER_PADDING_SIZE > d->bufCap) {
        u8* nb = (u8*)realloc(d->buf, size + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!nb) return 0;
        d->buf = nb;
        d->bufCap = size + AV_INPUT_BUFFER_PADDING_SIZE;
    }
    memcpy(d->buf, au, size);
    memset(d->buf + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    d->pkt->data = d->buf;
    d->pkt->size = (int)size;
    int r = ff->avcodec_send_packet(d->ctx, d->pkt);
    d->pkt->data = NULL;
    d->pkt->size = 0;
    u32 out = 0;
    if (r < 0) {
        static int _n = 0;
        if (PS3_LOG_FIRST(_n, 8))
            printf("[cellAdec] AC3 AU of %u bytes did not decode (%d)\n", size, r);
    }
    for (;;) {
        AVFrame* f = d->frame;
        if (ff->avcodec_receive_frame(d->ctx, f) < 0)
            break;                                  /* EAGAIN / EOF / error */
        int ch = f->ch_layout.nb_channels, ns = f->nb_samples;
        u32 bytes = (u32)ns * (u32)ch * 4u;
        if (ch < 1 || ch > 8 || ns <= 0 || out + bytes > ADEC_PCM_MAX_BYTES) {
            static int _n = 0;
            if (PS3_LOG_FIRST(_n, 4))
                printf("[cellAdec] dropping a decoded frame (%d samples x %d ch, %u bytes held)\n",
                       ns, ch, out);
            ff->av_frame_unref(f);
            continue;
        }
        u32 i = 0;
        for (int s = 0; s < ns; s++)
            for (int c = 0; c < ch; c++) {
                float v = adec_ff_sample(f, ch, c, s);
                u32 w;
                memcpy(&w, &v, 4);
                d->pcm[i++] = (w >> 24) | ((w >> 8) & 0xFF00u) | ((w << 8) & 0xFF0000u) | (w << 24);
            }
        vm_memcpy_to(dst + out, d->pcm, bytes);
        { static int _n = 0;
          if (PS3_LOG_FIRST(_n, 1))
              printf("[cellAdec] AC3 through libavcodec: %d samples x %d ch at %d Hz, %u bytes an AU\n",
                     ns, ch, f->sample_rate, bytes); }
        out += bytes;
        *channels = (u32)ch;
        ff->av_frame_unref(f);
    }
    return out;
}

/* One output sample of channel c (of n_out) from a frame of ch channels. Fewer
 * channels out than in: 5.1 (FFmpeg's order FL FR FC LFE BL BR, the PS3's
 * L R C LFE Ls Rs) folds down to stereo as ITU BS.775 without the LFE, scaled
 * so a full-scale centre and surround do not clip; otherwise the first n_out. */
static float adec_atx_mix(const AVFrame* f, int ch, int s, u32 c, u32 n_out)
{
    if ((int)n_out >= ch)
        return (int)c < ch ? adec_ff_sample(f, ch, (int)c, s) : 0.0f;
    if (n_out == 2 && ch >= 6) {
        const float k = 0.70710678f, g = 1.0f / (1.0f + 2.0f * 0.70710678f);
        const float side = adec_ff_sample(f, ch, c ? 5 : 4, s);
        return (adec_ff_sample(f, ch, (int)c, s) + k * adec_ff_sample(f, ch, 2, s) + k * side) * g;
    }
    if (n_out == 1 && ch >= 2)
        return 0.5f * (adec_ff_sample(f, ch, 0, s) + adec_ff_sample(f, ch, 1, s));
    return adec_ff_sample(f, ch, (int)c, s);
}

/* B4S: decode one ATRAC3plus AU (with or without its 8-byte ATS header) into
 * interleaved big-endian words at guest dst: n_out channels (0: the stream's),
 * bw_pcm word size. Returns the bytes stored (0: nothing came out);
 * *in_channels gets the stream's channel count. */
static u32 adec_ff_decode_atx(void* p, const u8* au, u32 size, u32 dst, u32 cfg, u32 block,
                              u32 n_out, u32 bw, u32* in_channels)
{
    AdecFf* d = (AdecFf*)p;
    const PS3FFmpeg* ff = d->ff;
    u32 rate = 48000;
    if (size >= 8 && au[0] == 0x0F && au[1] == 0xD0) {
        cfg = (au[2] >> 2) & 7u;
        block = (((u32)(au[2] & 3u) << 8 | au[3]) + 1u) * 8u;
        rate = k_atx_rate[au[2] >> 5] ? k_atx_rate[au[2] >> 5] : 48000u;
        au += 8;
        size -= 8;
    }
    const int ch = cfg < 8 ? k_atx_channels[cfg] : 0;
    if (!ch || !block || size < block) {
        static int _n = 0;
        if (PS3_LOG_FIRST(_n, 4))
            printf("[cellAdec] ATRAC3plus AU of %u bytes: no usable format (config %u, frame %u)\n",
                   size, cfg, block);
        return 0;
    }
    if ((!d->ctx || d->atxChannels != ch || d->atxBlock != block) && adec_atx_reopen(d, ch, block, rate) < 0)
        return 0;
    *in_channels = (u32)ch;
    if (!n_out || n_out > 8) n_out = (u32)ch;

    if (block + AV_INPUT_BUFFER_PADDING_SIZE > d->bufCap) {
        u8* nb = (u8*)realloc(d->buf, block + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!nb) return 0;
        d->buf = nb;
        d->bufCap = block + AV_INPUT_BUFFER_PADDING_SIZE;
    }
    memcpy(d->buf, au, block);
    memset(d->buf + block, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    d->pkt->data = d->buf;
    d->pkt->size = (int)block;
    int r = ff->avcodec_send_packet(d->ctx, d->pkt);
    d->pkt->data = NULL;
    d->pkt->size = 0;
    if (r < 0) {
        static int _n = 0;
        if (PS3_LOG_FIRST(_n, 8))
            printf("[cellAdec] ATRAC3plus AU of %u bytes did not decode (%d)\n", block, r);
    }
    const u32 wb = adec_atx_word_bytes(bw);
    u8* o8 = (u8*)d->pcm;
    u32 out = 0;
    for (;;) {
        AVFrame* f = d->frame;
        if (ff->avcodec_receive_frame(d->ctx, f) < 0)
            break;
        const int fch = f->ch_layout.nb_channels, ns = f->nb_samples;
        const u32 bytes = (u32)ns * n_out * wb;
        if (fch < 1 || ns <= 0 || out + bytes > ADEC_PCM_MAX_BYTES) {
            ff->av_frame_unref(f);
            continue;
        }
        u8* w = o8 + out;
        for (int s = 0; s < ns; s++)
            for (u32 c = 0; c < n_out; c++) {
                float v = adec_atx_mix(f, fch, s, c, n_out);
                if (wb == 2) {
                    int x = (int)(v * 32768.0f);
                    x = x < -32768 ? -32768 : x > 32767 ? 32767 : x;
                    *w++ = (u8)((u32)x >> 8);
                    *w++ = (u8)x;
                } else {
                    u32 u;
                    if (bw == 0x03u || bw == 0x04u) {
                        double dv = (double)v * 2147483648.0;
                        int32_t x = dv >= 2147483647.0 ? INT32_MAX : dv <= -2147483648.0 ? INT32_MIN : (int32_t)dv;
                        u = (u32)x;
                    } else {
                        memcpy(&u, &v, 4);
                    }
                    *w++ = (u8)(u >> 24); *w++ = (u8)(u >> 16); *w++ = (u8)(u >> 8); *w++ = (u8)u;
                }
            }
        out += bytes;
        ff->av_frame_unref(f);
    }
    if (out) vm_memcpy_to(dst, d->pcm, out);
    { static int _n = 0;
      if (out && PS3_LOG_FIRST(_n, 1))
          printf("[cellAdec] ATRAC3plus AU: %d ch in, %u out, %u-byte words, %u bytes of PCM\n",
                 ch, n_out, wb, out); }
    return out;
}

#else /* !PS3RECOMP_FFMPEG_RUNTIME */

static void* adec_ff_open(u32 codec_type) { (void)codec_type; return NULL; }
static void  adec_ff_close(void* p) { (void)p; }
static void  adec_ff_flush(void* p) { (void)p; }
static u32   adec_ff_decode(void* p, const u8* au, u32 size, u32 dst, u32* channels)
{ (void)p; (void)au; (void)size; (void)dst; (void)channels; return 0; }
static u32   adec_ff_decode_atx(void* p, const u8* au, u32 size, u32 dst, u32 cfg, u32 block,
                                u32 n_out, u32 bw, u32* in_channels)
{ (void)p; (void)au; (void)size; (void)dst; (void)cfg; (void)block; (void)n_out; (void)bw; (void)in_channels;
  return 0; }

#endif /* PS3RECOMP_FFMPEG_RUNTIME */

/* Fire one guest callback.
 *
 * The guest's cbFunc is a guest EA naming an OPD, so it goes through the
 * recompiled code's dispatcher. It used to be cast to a host function pointer
 * and called directly, which jumped to the guest address as host code:
 *
 *     [CRASH] code=0xC0000005 rip=00000000001B5F00
 *     [CRASH] last HLE NID (cellAdecDecodeAu)
 *
 * 0x1B5F00 is the guest OPD. That crash is what this function exists to stop.
 *
 * ponytail: dispatched SYNCHRONOUSLY on the caller's thread rather than from a
 * decoder thread as lv2 does. The ceiling is a guest callback that blocks
 * waiting on the thread that called DecodeAu -- give this its own thread if a
 * title ever deadlocks here. */
static void adec_notify(CellAdecHandle handle, u32 msg_type, s32 msg_data)
{
    if (handle >= MAX_ADEC || !s_adec[handle].in_use) return;
    const AdecSlot* a = &s_adec[handle];
    { static int _n = 0;
      if (PS3_LOG_FIRST(_n, 4))
          printf("[cellAdec] notify h=%u msg=%u data=0x%X cb=0x%08X arg=0x%08X caller=%d\n",
                 handle, msg_type, (unsigned)msg_data, a->cbFunc, a->cbArg,
                 g_ps3_guest_caller ? 1 : 0); }
    if (!a->cbFunc || !g_ps3_guest_caller) return;
    g_ps3_guest_caller(a->cbFunc, (u64)handle, (u64)msg_type,
                       (u64)(s64)msg_data, (u64)a->cbArg, 0, 0, 0, 0);
}

/* ---------------------------------------------------------------------------
 * API implementations
 * -----------------------------------------------------------------------*/

/* cellAdecQueryAttr: how much work memory the decoder wants, before Open.
 * CellAdecAttr (guest, big-endian): +0 u32 workMemSize, +4 u32 adecVerUpper,
 * +8 u32 adecVerLower. Decoding is host-side and never touches the buffer;
 * see cellVdecQueryAttr. */
s32 cellAdecQueryAttr(const CellAdecType* type, void* attr)
{
    u32 ea = (u32)(uintptr_t)attr;
    if (!type || !ea)
        return (s32)CELL_ADEC_ERROR_ARG;
    vm_write32(ea + 0x0, 0x40000);    /* workMemSize: 256 KB */
    vm_write32(ea + 0x4, 0x00010000); /* adecVerUpper */
    vm_write32(ea + 0x8, 0);          /* adecVerLower */
    return CELL_OK;
}

/* cellAdecOpen(type, res, cb, handle) -- FOUR arguments.
 *
 * This took five, splitting the guest's CellAdecCb struct into cbFunc + cbArg,
 * which pushed `handle` off r6 onto r7. r7 held whatever happened to be there, so
 * the null check failed and every Open returned CELL_ADEC_ERROR_ARG. ps1_netemu
 * opens a decoder for CD-DA/XA audio inside its CD-ROM constructor and gives up on
 * the error -- so the disc was never mounted and the emulator sat in its run loop
 * with nothing to run. Signature confirmed against RPCS3 (Modules/cellAdec.cpp).
 *
 * cb is a guest pointer to { u32 cbFunc; u32 cbArg; }. */
s32 cellAdecOpen(const CellAdecType* type, const CellAdecResource* res,
                 const CellAdecCb* cb, CellAdecHandle* handle)
{
    (void)res;

    u32 codec_type = type ? vm_read32(GUEST_EA(type)) : 0;   /* audioCodecType */
    u32 cb_ea      = (u32)(uintptr_t)cb;
    u32 handle_ea  = (u32)(uintptr_t)handle;
    printf("[cellAdec] Open(codecType=%u, cb=0x%08X, handle=0x%08X)\n",
           codec_type, cb_ea, handle_ea);

    if (!type || !handle_ea)
        return (s32)CELL_ADEC_ERROR_ARG;

    for (int i = 0; i < MAX_ADEC; i++) {
        if (!s_adec[i].in_use) {
            memset(&s_adec[i], 0, sizeof(AdecSlot));
            s_adec[i].in_use    = 1;
            s_adec[i].codecType = codec_type;
            if (cb_ea) {
                s_adec[i].cbFunc = vm_read32(cb_ea + 0);
                s_adec[i].cbArg  = vm_read32(cb_ea + 4);
            }
            /* The PcmItem is handed to the guest BY POINTER, so it cannot live
             * in host memory -- returning &host_struct is what crashed here
             * once already. */
            s_adec[i].itemEa = ADEC_ITEM_EA(i);
            s_adec[i].pcmEa  = ADEC_PCM_EA(i);
            s_adec[i].ff     = adec_ff_open(codec_type);
            vm_write32(handle_ea, (u32)i);
            printf("[cellAdec] Open -> handle=%u item=0x%08X pcm=0x%08X%s\n",
                   i, s_adec[i].itemEa, s_adec[i].pcmEa,
                   s_adec[i].ff ? " (decoding with libavcodec)" : "");
            return CELL_OK;
        }
    }
    return (s32)CELL_ADEC_ERROR_BUSY;
}

/* B4S: cellAdecOpenEx(type, const CellAdecResourceEx*, const CellAdecCb*, handle*). The extended resource only
 * adds SPURS placement, which a host decoder has no use for. Sengoku Basara 4's movie player opens its ATRAC3plus
 * decoder this way; unregistered, it was faked OK with the handle left unset. */
s32 cellAdecOpenEx(const CellAdecType* type, const void* resEx, const CellAdecCb* cb, CellAdecHandle* handle)
{
    return cellAdecOpen(type, (const CellAdecResource*)resEx, cb, handle);
}

s32 cellAdecClose(CellAdecHandle handle)
{
    printf("[cellAdec] Close(handle=%u)\n", handle);

    if (handle >= MAX_ADEC || !s_adec[handle].in_use)
        return (s32)CELL_ADEC_ERROR_ARG;

    adec_ff_close(s_adec[handle].ff);
    free(s_adec[handle].au);
    s_adec[handle].ff = NULL;
    s_adec[handle].au = NULL;
    s_adec[handle].auCap = 0;
    s_adec[handle].in_use = 0;
    return CELL_OK;
}

s32 cellAdecStartSeq(CellAdecHandle handle, void* param)
{
    printf("[cellAdec] StartSeq(handle=%u)\n", handle);

    if (handle >= MAX_ADEC || !s_adec[handle].in_use)
        return (s32)CELL_ADEC_ERROR_ARG;

    /* B4S: ATRACX takes a CellAdecParamAtracX (big-endian): s32 sampling_freq, ch_config_idx, nch_out,
     * nbytes; u8 extra_config_data[4] @0x10; s32 bw_pcm @0x14; u8 downmix_flag @0x18, ATS_header_flag @0x19. */
    AdecSlot* a = &s_adec[handle];
    const u32 pa = GUEST_EA(param);
    if (ADEC_IS_ATX(a->codecType) && pa) {
        a->atxCfg    = vm_read32(pa + 0x04);
        a->atxNchOut = vm_read32(pa + 0x08);
        a->atxNbytes = vm_read32(pa + 0x0C);
        a->atxWord   = vm_read32(pa + 0x14);
        printf("[cellAdec] ATRACX param: freq=%u ch_config=%u nch_out=%u nbytes=%u bw_pcm=0x%X downmix=%u ats=%u\n",
               vm_read32(pa + 0x00), a->atxCfg, a->atxNchOut, a->atxNbytes, a->atxWord,
               vm_read8(pa + 0x18), vm_read8(pa + 0x19));
    }

    s_adec[handle].seqStarted = 1;
    adec_ff_flush(s_adec[handle].ff);   /* a new sequence starts clean */
    return CELL_OK;
}

s32 cellAdecEndSeq(CellAdecHandle handle)
{
    /* ADEC_WHO=1: name the guest function driving this. The title calls EndSeq
     * hundreds of times against a single StartSeq, and the image has eight
     * EndSeq call sites -- the backtrace says which one. */
    { static int _n = -1;
      if (_n < 0) _n = getenv("ADEC_WHO") ? 0 : -2;
      if (_n >= 0 && _n < 8) { _n++;
          /* The guest lr, not a host backtrace. ppu_guest_caller maps host
           * frames to the nearest lifted function, and here it landed on
           * func_00013040 -- a single `blr`, so plainly a mis-attribution.
           * lr is written by the `bl` to the import stub, so it is exactly
           * (call site + 4) for a call like this one. */
          extern PPU_THREAD_LOCAL ppu_context* g_active_ctx;
          printf("[cellAdec] EndSeq from guest lr=0x%08X tid=%llu\n",
                 g_active_ctx ? (u32)g_active_ctx->lr : 0u,
                 g_active_ctx ? (unsigned long long)g_active_ctx->thread_id : 0ull); } }
    printf("[cellAdec] EndSeq(handle=%u) after %u AUs\n", handle,
           handle < MAX_ADEC ? s_adec[handle].auCount : 0u);

    if (handle >= MAX_ADEC || !s_adec[handle].in_use)
        return (s32)CELL_ADEC_ERROR_ARG;

    s_adec[handle].seqStarted = 0;

    adec_notify(handle, CELL_ADEC_MSG_TYPE_SEQDONE, CELL_OK);

    return CELL_OK;
}

s32 cellAdecDecodeAu(CellAdecHandle handle, const CellAdecAuInfo* auInfo)
{
    if (handle >= MAX_ADEC || !s_adec[handle].in_use)
        return (s32)CELL_ADEC_ERROR_ARG;
    if (!auInfo)
        return (s32)CELL_ADEC_ERROR_ARG;

    AdecSlot* a = &s_adec[handle];
    const u32 au = GUEST_EA(auInfo);
    const u32 au_addr = vm_read32(au + (u32)offsetof(CellAdecAuInfo, startAddr));
    const u32 au_size = vm_read32(au + (u32)offsetof(CellAdecAuInfo, size));
    /* The AU info, read before AUDONE gives it back to the title. */
    const u32 au_w[4] = { vm_read32(au + 0x08), vm_read32(au + 0x0C),
                          vm_read32(au + 0x10), vm_read32(au + 0x14) };

    /* B4S: a movie's audio is ~23 AUs a second: the first few, then ADEC_TRACE. */
    { static int _n = 0, s_tr = -1;
      if (s_tr < 0) s_tr = getenv("ADEC_TRACE") ? 1 : 0;
      if (s_tr || _n++ < 4)
          printf("[cellAdec] DecodeAu(handle=%u, addr=0x%X, size=%u)\n",
                 handle, au_addr, au_size); }

    /* The AC3 / ATRACX bytes are copied out first, too: AUDONE hands their buffer
     * back to the title's demuxer, which may refill it at once. */
    const u8* data = NULL;
    if ((a->codecType == CELL_ADEC_TYPE_AC3 || ADEC_IS_ATX(a->codecType)) &&
        au_addr && au_size && au_size <= 0x10000u) {
        if (au_size > a->auCap) {
            u8* nb = (u8*)realloc(a->au, au_size);
            if (nb) { a->au = nb; a->auCap = au_size; }
        }
        if (au_size <= a->auCap) {
            vm_memcpy_from(a->au, au_addr, au_size);
            data = a->au;
        }
    }

    /* Step 1: report the AU consumed. msgData is the AU INFO ADDRESS, not a
     * status -- see RPCS3 Modules/cellAdec.cpp:1345. A decoder that tracks its
     * outstanding AUs by address gets a null back if this is CELL_OK. */
    adec_notify(handle, CELL_ADEC_MSG_TYPE_AUDONE, (s32)au);

    /* Step 2: the PCM. AC3 through libavcodec when it is there; otherwise
     * silence of the codec's frame size (AC3: 1536 samples in the frame's
     * channels), so a title that counts PCM against time still runs. */
    a->auCount++;
    {
        const u32 it = a->itemEa;
        u32 ch = 0;
        const int atx = ADEC_IS_ATX(a->codecType);
        u32 bytes = 0;
        if (a->ff && data)
            bytes = atx ? adec_ff_decode_atx(a->ff, data, au_size, a->pcmEa, a->atxCfg, a->atxNbytes,
                                             a->atxNchOut, a->atxWord, &ch)
                        : adec_ff_decode(a->ff, data, au_size, a->pcmEa, &ch);
        if (bytes == 0) {
            if (a->codecType == CELL_ADEC_TYPE_AC3) {
                ch = adec_ac3_channels(data, data ? au_size : 0);
                bytes = ADEC_AC3_SAMPLES * (ch ? ch : 2u) * 4u;
            } else if (atx) {
                /* A real frame's worth: 2048 samples in the channels asked for. */
                u32 cfg = (data && au_size >= 8 && data[0] == 0x0F && data[1] == 0xD0) ? (data[2] >> 2) & 7u
                                                                                       : a->atxCfg;
                u32 n = a->atxNchOut ? a->atxNchOut : (cfg < 8 && k_atx_channels[cfg]) ? k_atx_channels[cfg] : 2u;
                if (n > 8) n = 2;
                bytes = ADEC_ATX_SAMPLES * n * adec_atx_word_bytes(a->atxWord);
            } else {
                bytes = ADEC_PCM_BYTES;
            }
            vm_memset(a->pcmEa, 0, bytes);
        }
        a->pcmBytes = bytes;

        vm_write32(it + PCMITEM_PCM_HANDLE, (u32)handle);
        vm_write32(it + PCMITEM_STATUS,     0);              /* CELL_OK */
        vm_write32(it + PCMITEM_START_ADDR, a->pcmEa);
        vm_write32(it + PCMITEM_SIZE,       bytes);
        /* bsiInfo must point at a codec info block, not be null. Resistance:
         * Fall of Man sizes each AC3 block from bsiInfo+0x14; with a null
         * pointer that read address 0x14 and came back 0, so its ring buffer
         * never filled, it never started its audio port, and its movie player
         * waited forever. Other titles' PCMOUT handlers take the AU's
         * PCM size from the same word. ponytail: only that output-size word is
         * filled; the rest of the block is zero until a title reads another
         * field. */
        const u32 bsi = ADEC_BSI_EA(handle);
        for (u32 o = 0; o < ADEC_BSI_BYTES; o += 4) vm_write32(bsi + o, 0);
        vm_write32(bsi + 0x14, bytes);
        if (atx && data && au_size >= 8 && data[0] == 0x0F && data[1] == 0xD0) {
            /* CellAdecAtracXInfo { be32 samplingFreq, channelConfigIndex, nbytes }. */
            vm_write32(bsi + 0x00, k_atx_rate[data[2] >> 5]);
            vm_write32(bsi + 0x04, (data[2] >> 2) & 7u);
            vm_write32(bsi + 0x08, (((u32)(data[2] & 3u) << 8 | data[3]) + 1u) * 8u);
        }
        vm_write32(it + PCMITEM_BSI_INFO,   bsi);
        /* Echo the AU back, which is what a real decoder does -- the guest
         * matches returned PCM against the AU it submitted. */
        vm_write32(it + PCMITEM_AU_START,        au_addr);
        vm_write32(it + PCMITEM_AU_SIZE,         au_size);
        vm_write32(it + PCMITEM_AU_PTS_HI,       au_w[0]);
        vm_write32(it + PCMITEM_AU_PTS_LO,       au_w[1]);
        vm_write32(it + PCMITEM_AU_USERDATA,     au_w[2]);
        vm_write32(it + PCMITEM_AU_USERDATA + 4, au_w[3]);
    }
    a->hasPcm = 1;

    adec_notify(handle, CELL_ADEC_MSG_TYPE_PCMOUT, CELL_OK);

    return CELL_OK;
}

s32 cellAdecGetPcm(CellAdecHandle handle, void* outBuffer)
{
    { static int _n = 0; if (PS3_LOG_FIRST(_n, 6))
        printf("[cellAdec] GetPcm(handle=%u out=0x%08X)\n",
               handle, GUEST_EA(outBuffer)); }
    /* MOVIE-DEBUG (local only) */
    { static int _d = 0; if (getenv("B4S_NC_DUMP") && _d++ < 2) {
        extern PPU_THREAD_LOCAL ppu_context* g_active_ctx;
        printf("[adec-dbg] GetPcm lr=0x%08X r31=0x%08X\n", g_active_ctx ? (u32)g_active_ctx->lr : 0,
               g_active_ctx ? (u32)g_active_ctx->gpr[31] : 0);
        const u32 o = g_active_ctx ? (u32)g_active_ctx->gpr[31] : 0;
        if (o) { printf("[adec-dbg] obj+0x160:"); for (u32 w = 0; w < 32; w++) printf(" %08X", vm_read32(o + 0x160 + 4 * w)); printf("\n"); }
        printf("[adec-dbg] 15000040:"); for (u32 w = 0; w < 64; w++) printf(" %08X", vm_read32(0x15000040u + 4 * w)); printf("\n"); } }
    if (handle >= MAX_ADEC || !s_adec[handle].in_use)
        return (s32)CELL_ADEC_ERROR_ARG;

    if (!s_adec[handle].hasPcm)
        return (s32)CELL_ADEC_ERROR_EMPTY;

    /* outBuffer is the GUEST's buffer: the AU's PCM block goes there, the
     * size the item and bsiInfo+0x14 announced. Leaving it untouched hands the
     * title whatever happened to be there, which it then plays. */
    { const u32 out = GUEST_EA(outBuffer);
      const AdecSlot* a = &s_adec[handle];
      if (out && a->pcmBytes)
          vm_memcpy_to(out, vm_ptr8(a->pcmEa), a->pcmBytes); }

    s_adec[handle].hasPcm = 0;
    return CELL_OK;
}

s32 cellAdecGetPcmItem(CellAdecHandle handle, const CellAdecPcmItem** pcmItem)
{
    { static int _n = 0; if (PS3_LOG_FIRST(_n, 6))
        printf("[cellAdec] GetPcmItem(handle=%u out=0x%08X hasPcm=%d)\n",
               handle, GUEST_EA(pcmItem),
               handle < MAX_ADEC ? s_adec[handle].hasPcm : -1); }
    if (handle >= MAX_ADEC || !s_adec[handle].in_use)
        return (s32)CELL_ADEC_ERROR_ARG;

    if (!s_adec[handle].hasPcm)
        return (s32)CELL_ADEC_ERROR_EMPTY;

    /* pcmItem is a GUEST CellAdecPcmItem**. Writing &host_struct here put a
     * HOST address into guest memory; the guest dereferenced it and died on a
     * wild address (rip 0x870D0E, fault 0xCFFDFFF0). Write the guest EA. */
    if (pcmItem)
        vm_write32(GUEST_EA(pcmItem), s_adec[handle].itemEa);

    return CELL_OK;
}
