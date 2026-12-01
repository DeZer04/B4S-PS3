/*
 * ps3recomp - cellDmux HLE implementation: a PAMF (MPEG-2 program stream) demuxer
 *
 * B4S: the title hands the demuxer its movie file in chunks (SetStream). Each
 * chunk is a run of 2048-byte MPEG-2 PS packs; a worker thread per demuxer
 * parses them, collects the payload of every enabled elementary stream (ES),
 * cuts it into access units (AUs), copies each AU into the memory the title
 * gave that ES (EnableEs) and announces it with AU_FOUND. The title takes the
 * oldest AU with GetAu, decodes it (cellVdec / cellAdec, which read it in
 * place) and hands the memory back with ReleaseAu. When a chunk is used up
 * the title gets DEMUX_DONE and may pass the next; FlushEs pushes out the AU
 * still being collected (the last picture of a movie has no start code after
 * it) and answers FLUSH_DONE.
 *
 * What this was before: a null demuxer with the real ABI that found no AU, so
 * a movie read to its end without a picture. That mode is kept, and it is the
 * default when no decoder could show the pictures anyway (no FFmpeg loaded):
 * then the movies end at once, as every earlier build had it, and pad scripts
 * that count on that keep working.
 *   PS3_DMUX=null   always the null demuxer
 *   PS3_DMUX=pamf   always demux (with no FFmpeg the pictures are black)
 *   PS3_DMUX_TRACE=1  one line per AU
 *
 * The PAMF facts used (checked against Sengoku Basara 4's op_01.pam, 1280x720
 * MPEG-2 + stereo ATRAC3plus, and its 152 other movies):
 *   - pack header 00 00 01 BA (MPEG-2 form, 14 bytes + stuffing); a pack
 *     holds one PES packet, sometimes a system header (BB), private stream 2
 *     (BF) or padding (BE) besides;
 *   - video is PES stream id E0+n; only the PES in which an I picture starts
 *     carries a PTS/DTS (244 time stamps for 3309 pictures), so most AUs have
 *     none (CODEC_TS_INVALID), as on hardware, and the decoder side fills in;
 *   - audio is private stream 1 (BD) with a 4-byte header: sub stream id
 *     (00+n ATRAC3plus, 20+n user data, 30+n AC3, 40+n LPCM), a zero byte, and
 *     a be16 offset from the end of that header to the first AU that starts in
 *     the packet (FFFF: none does). Its PTS is that AU's;
 *   - an ATRAC3plus AU is its 8-byte header (0F D0, then 3 bits sample rate,
 *     3 bits channel configuration, 10 bits frame size / 8 - 1) and the frame:
 *     1032 bytes for op_01's 2-channel 48 kHz track.
 *   An MPEG-2 video AU is one picture with the sequence / GOP headers in front
 *   of it; an AVC AU starts at an access unit delimiter (PS3 AVC always has
 *   them). AC3, LPCM and user data: one AU per PES payload -- ponytail, no
 *   title here uses them to check the framing against.
 *
 * Guest layouts (big-endian), from the SDK structs as RPCS3 documents them:
 *   CellDmuxAuInfo   { u32 auAddr, auSize, auMaxSize; u64 userData @0x10;
 *                      u32 ptsUpper, ptsLower, dtsUpper, dtsLower @0x18 }
 *   CellDmuxAuInfoEx { u32 auAddr, auSize, reserved; bool isRap @0xC;
 *                      u64 userData @0x10; CellCodecTimeStamp pts @0x18, dts @0x20 }
 *   CellDmuxMsg / CellDmuxEsMsg { u32 msgType; u64 supplementalInfo @8 }
 *   CellCodecEsFilterId { u32 filterIdMajor, filterIdMinor, supplementalInfo1, 2 }
 * Each AU sits in ES memory as a 128-byte record head -- AuInfoEx at +0, the
 * AU-specific info (zeros) at +0x30, AuInfo at +0x40 -- with the AU at +0x80.
 * Records are allocated round the ES memory in order and freed in order.
 *
 * Callbacks run on the demuxer's worker thread, as the library's own thread
 * does, through g_ps3_guest_caller, never under the lock (a title's AU_FOUND
 * handler may call GetAu at once). The message structs are built in the work
 * memory the title handed Open (sized by QueryAttr): the demuxer's at +0, ES
 * slot e's at +0x20 + e * 0x10.
 */

#include "cellDmux.h"
#include <stdio.h>
#include <stdlib.h>   /* getenv */
#include <string.h>
#include "../../runtime/ppu/ppu_memory.h"   /* vm_read / vm_write: guest EA -> host, byte-swapped */
#include "../../runtime/platform/win32_compat.h"   /* SRWLOCK, CONDITION_VARIABLE, CreateThread on POSIX */
#include "ps3emu/guest_call.h"   /* g_ps3_guest_caller -- the callbacks are GUEST OPDs */
#include "ffmpeg_runtime.h"      /* ps3_ffmpeg_get: the default mode follows it */

/* Handles the guest sees: nonzero, and recognisably ours. */
#define DMUX_HANDLE_BASE  0x0D300000u
#define DMUX_ES_BASE      0x0D3E0000u

/* Work memory asked for (QueryAttr / QueryEsAttr). The demuxer's own only
 * holds the message structs. ES memory holds the AUs: the sizes are the ones
 * the PS3 library asks for (video ~0x45FA49, audio ~0x73D9 per RPCS3's notes),
 * rounded up. op_01.pam's largest picture is 413 KB; an ATRAC3plus record is
 * 1280 bytes. The null demuxer asks 0x10000 for everything, as it always did. */
#define DMUX_MEM_SIZE       0x10000u
#define DMUX_ES_MEM_VIDEO   0x460000u
#define DMUX_ES_MEM_AUDIO   0x8000u
#define DMUX_ES_MEM_NULL    0x10000u
#define DMUX_MSG_ES(e)      (0x20u + (u32)(e) * 0x10u)

#define PACK_SIZE   2048u
#define AU_HEAD     0x80u        /* record head before each AU in ES memory */
#define AU_QMAX     1024         /* AUs held per ES */
#define MARKS_MAX   64           /* PES time stamps waiting for their AU */
#define TS_NONE     (~0ull)      /* CODEC_TS_INVALID in both words */

enum { ES_M2V, ES_AVC, ES_ATRACX, ES_AC3, ES_LPCM, ES_USER };
static const char* const k_kind_name[] = { "M2V", "AVC", "ATRAC3plus", "AC3", "LPCM", "user data" };

typedef struct { s64 off; u64 pts, dts; } TsMark;   /* off: stage offset of the AU it belongs to */
typedef struct { u32 off, total; } AuRec;            /* a record in ES memory */

typedef struct {
    int    in_use;
    int    nullMode;
    u32    streamType;
    u32    cbFunc, cbArg;     /* CellDmuxCb: guest OPD of cbMsgFunc, its argument */
    u32    memAddr;           /* CellDmuxMsg is built at memAddr */
    /* the stream (SetStream) being demuxed */
    int    busy;              /* not yet answered with DEMUX_DONE */
    u32    sAddr, sSize, sPos;
    u64    sUserData;
    u32    packs, badPacks;
    int    stop;
    HANDLE thread;
} DmuxSlot;

typedef struct {
    int in_use;
    u32 dmux;                 /* owning DmuxSlot index */
    u32 cbFunc, cbArg;        /* CellDmuxEsCb */
    u32 memAddr, memSize;     /* ES memory: the AU records */
    u32 fid[4];               /* CellCodecEsFilterId */
    int kind;
    u32 epoch;                /* bumped by ResetEs / DisableEs: a worker mid-AU drops it */
    /* the AU being collected, host side */
    u8* stage;
    u32 len, cap;
    u32 scan;                 /* stage offset the start-code scan resumes at */
    int synced;               /* stage[0] starts an AU */
    int seenPic;              /* ... and that AU has picture data */
    int rap;                  /* ... and is a random access point */
    TsMark marks[MARKS_MAX];
    u32 nmarks;
    /* AUs in ES memory, oldest first; the first qGot of them are handed out */
    AuRec q[AU_QMAX];
    u32 qHead, qCount, qGot;
    u32 wr;                   /* where the next record goes */
    int flushReq;
    u32 auTotal, dropped;
    u32 fullWaits;            /* times the worker found this ES full (logged twice) */
} DmuxEsSlot;

static DmuxSlot   s_dmux[CELL_DMUX_MAX_HANDLES];
static DmuxEsSlot s_es[CELL_DMUX_MAX_ES];
static SRWLOCK            s_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_cv;   /* zero-init == CONDITION_VARIABLE_INIT */

static int dmux_slot(CellDmuxHandle h)
{
    u32 i = h - DMUX_HANDLE_BASE;
    return (i < CELL_DMUX_MAX_HANDLES && s_dmux[i].in_use) ? (int)i : -1;
}

static int es_slot(CellDmuxEsHandle h)
{
    u32 i = h - DMUX_ES_BASE;
    return (i < CELL_DMUX_MAX_ES && s_es[i].in_use) ? (int)i : -1;
}

static u32 be16(const u8* p) { return ((u32)p[0] << 8) | p[1]; }
static u32 be32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

/* A 33-bit PES time stamp (5 bytes, marker bits interleaved). */
static u64 pes_ts(const u8* b)
{
    return ((u64)((b[0] >> 1) & 7) << 30) | ((u64)b[1] << 22) | ((u64)(b[2] >> 1) << 15) |
           ((u64)b[3] << 7) | (u64)(b[4] >> 1);
}

static int dmux_trace(void)
{
    static int t = -1;
    if (t < 0) { const char* e = getenv("PS3_DMUX_TRACE"); t = (e && *e && *e != '0') ? 1 : 0; }
    return t;
}

/* Demux for real, or the null demuxer? Decided once (see the top). */
static int dmux_pamf_mode(void)
{
    static int m = -1;
    if (m >= 0) return m;
    const char* e = getenv("PS3_DMUX");
    if (e && strcmp(e, "null") == 0) m = 0;
    else if (e && strcmp(e, "pamf") == 0) m = 1;
    else {
#ifdef PS3RECOMP_FFMPEG_RUNTIME
        m = ps3_ffmpeg_get() != NULL;
#else
        m = 0;
#endif
    }
    printf("[cellDmux] %s demuxer (%s)\n", m ? "PAMF" : "null",
           e && *e ? "PS3_DMUX" : m ? "FFmpeg is loaded" : "no FFmpeg to decode with");
    return m;
}

/* CellDmuxMsg / CellDmuxEsMsg: { be32 msgType; be64 supplementalInfo @8 }. */
static void write_msg(u32 ea, u32 type, u64 info)
{
    vm_write32(ea + 0, type);
    vm_write32(ea + 4, 0);
    vm_write64(ea + 8, info);
}

/* Messages. Called with the lock held; they drop it around the guest call. */
static void notify_dmux(u32 i, u32 type, u64 info)
{
    DmuxSlot* d = &s_dmux[i];
    const u32 fn = d->cbFunc, arg = d->cbArg, msg = d->memAddr;
    ReleaseSRWLockExclusive(&s_lock);
    if (fn && msg && g_ps3_guest_caller) {
        write_msg(msg, type, info);
        g_ps3_guest_caller(fn, DMUX_HANDLE_BASE + i, msg, arg, 0, 0, 0, 0, 0);
    }
    AcquireSRWLockExclusive(&s_lock);
}

static void notify_es(u32 i, u32 e, u32 type, u64 info)
{
    const int live = s_es[e].in_use && s_es[e].dmux == i;
    const u32 fn = s_es[e].cbFunc, arg = s_es[e].cbArg, msg = s_dmux[i].memAddr + DMUX_MSG_ES(e);
    ReleaseSRWLockExclusive(&s_lock);
    if (live && fn && s_dmux[i].memAddr && g_ps3_guest_caller) {
        write_msg(msg, type, info);
        g_ps3_guest_caller(fn, DMUX_HANDLE_BASE + i, DMUX_ES_BASE + e, msg, arg, 0, 0, 0, 0);
    }
    AcquireSRWLockExclusive(&s_lock);
}

/* ---------------------------------------------------------------------------
 * The stage: one ES's payload, host side, from the start of the AU being
 * collected. Time stamps are marks at the stage offset of the AU they belong to
 * (video: the PES start, so the first AU starting at or after it; audio: the AU
 * the PES header points at).
 * -----------------------------------------------------------------------*/

static void stage_drop(DmuxEsSlot* es, u32 n)
{
    if (n > es->len) n = es->len;
    memmove(es->stage, es->stage + n, es->len - n);
    es->len -= n;
    es->scan = es->scan > n ? es->scan - n : 0;
    for (u32 k = 0; k < es->nmarks; k++) es->marks[k].off -= n;
}

static void stage_clear(DmuxEsSlot* es)
{
    es->len = es->scan = 0;
    es->synced = es->seenPic = es->rap = 0;
    es->nmarks = 0;
}

static int stage_append(DmuxEsSlot* es, const u8* p, u32 n)
{
    if (es->len + n > es->cap) {
        u32 nc = es->cap ? es->cap : 0x10000u;
        while (nc < es->len + n) nc *= 2;
        u8* nb = (u8*)realloc(es->stage, nc);
        if (!nb) return -1;
        es->stage = nb;
        es->cap = nc;
    }
    memcpy(es->stage + es->len, p, n);
    es->len += n;
    return 0;
}

static void add_mark(DmuxEsSlot* es, s64 off, u64 pts, u64 dts)
{
    if (es->nmarks == MARKS_MAX) {
        memmove(es->marks, es->marks + 1, (MARKS_MAX - 1) * sizeof(TsMark));
        es->nmarks--;
    }
    es->marks[es->nmarks].off = off;
    es->marks[es->nmarks].pts = pts;
    es->marks[es->nmarks].dts = dts != TS_NONE ? dts : pts;   /* no DTS: it is the PTS */
    es->nmarks++;
}

/* The time stamps of the AU at stage offset 0: the last mark at or before it. */
static void take_ts(DmuxEsSlot* es, u64* pts, u64* dts)
{
    *pts = *dts = TS_NONE;
    u32 k = 0;
    while (k < es->nmarks && es->marks[k].off <= 0) {
        *pts = es->marks[k].pts;
        *dts = es->marks[k].dts;
        k++;
    }
    memmove(es->marks, es->marks + k, (es->nmarks - k) * sizeof(TsMark));
    es->nmarks -= k;
}

/* ---------------------------------------------------------------------------
 * AU boundaries: the length of the complete AU at stage[0], or 0 when it is
 * not complete yet. `final` (a flush): what is left is the last AU.
 * -----------------------------------------------------------------------*/

/* MPEG-2 video: an AU is a picture with the sequence / GOP headers before it; the
 * next one starts at a sequence header (B3), GOP (B8) or picture (00) start code
 * that follows slice data. A sequence end code (B7) closes the AU it ends. */
static u32 m2v_next(DmuxEsSlot* es, int final)
{
    const u8* s = es->stage;
    const u32 n = es->len;
    if (!es->synced) {
        for (u32 j = es->scan; j + 4 <= n; j++)
            if (!s[j] && !s[j + 1] && s[j + 2] == 1 && (s[j + 3] == 0xB3 || s[j + 3] == 0xB8 || !s[j + 3])) {
                stage_drop(es, j);
                es->synced = 1;
                es->scan = 0;
                return m2v_next(es, final);
            }
        stage_drop(es, n > 3 ? n - 3 : 0);
        return 0;
    }
    for (u32 j = es->scan; j + 4 <= n; j++) {
        if (s[j + 2] > 1) { j += 2; continue; }        /* no 00 00 01 can end before j+3 */
        if (s[j] || s[j + 1] || s[j + 2] != 1) continue;
        const u8 c = s[j + 3];
        if (c >= 0x01 && c <= 0xAF) { es->seenPic = 1; j += 3; continue; }
        if ((c == 0xB3 || c == 0xB8 || c == 0x00) && es->seenPic) {
            es->scan = j;
            return j;
        }
        if (c == 0xB3) es->rap = 1;
        if (c == 0x00 && j + 6 <= n && ((s[j + 5] >> 3) & 7) == 1) es->rap = 1;   /* I picture */
        if (c == 0xB7 && es->seenPic) {
            es->scan = j + 4;
            return j + 4;
        }
    }
    es->scan = n > 3 ? n - 3 : 0;
    return (final && es->seenPic) ? n : 0;
}

/* AVC: an AU starts at an access unit delimiter (NAL 9), or -- for streams
 * without them -- at an SPS/PPS/SEI or a slice with first_mb_in_slice 0 that
 * follows slice data. A 4-byte start code's leading zero goes with the new AU. */
static u32 avc_next(DmuxEsSlot* es, int final)
{
    const u8* s = es->stage;
    const u32 n = es->len;
    if (!es->synced) {
        for (u32 j = es->scan; j + 4 <= n; j++)
            if (!s[j] && !s[j + 1] && s[j + 2] == 1) {
                const u8 t = s[j + 3] & 0x1F;
                if (t == 9 || t == 7 || t == 6 || t == 5) {
                    stage_drop(es, j);
                    es->synced = 1;
                    es->scan = 0;
                    return avc_next(es, final);
                }
            }
        stage_drop(es, n > 3 ? n - 3 : 0);
        return 0;
    }
    for (u32 j = es->scan; j + 5 <= n; j++) {
        if (s[j] || s[j + 1] || s[j + 2] != 1) continue;
        const u8 t = s[j + 3] & 0x1F;
        int boundary = 0;
        if (t == 1 || t == 5) {
            if (es->seenPic && (s[j + 4] & 0x80)) boundary = 1;   /* first_mb_in_slice == 0 */
            else { es->seenPic = 1; if (t == 5) es->rap = 1; }
        } else if ((t == 9 || t == 7 || t == 8 || t == 6) && es->seenPic) {
            boundary = 1;
        }
        if (boundary) {
            const u32 at = (j > 0 && !s[j - 1]) ? j - 1 : j;
            if (at == 0) { es->seenPic = 0; continue; }
            es->scan = at;
            return at;
        }
    }
    es->scan = n > 4 ? n - 4 : 0;
    return (final && es->seenPic) ? n : 0;
}

/* ATRAC3plus: header 0F D0 + 6 bytes, then (bits 0-9 of be16 @2 + 1) * 8 bytes. */
static u32 atx_next(DmuxEsSlot* es, int final)
{
    (void)final;   /* a partial frame is no use to the decoder */
    const u8* s = es->stage;
    if (!es->synced || es->len < 8)
        return 0;
    if (s[0] != 0x0F || s[1] != 0xD0) {
        printf("[cellDmux] ATRAC3plus stream lost sync (%02X %02X); waiting for the next AU pointer\n", s[0], s[1]);
        stage_clear(es);
        return 0;
    }
    const u32 size = 8u + (((u32)(s[2] & 3) << 8 | s[3]) + 1u) * 8u;
    return es->len >= size ? size : 0;
}

static u32 es_next_au(DmuxEsSlot* es, int final)
{
    switch (es->kind) {
    case ES_M2V:    return m2v_next(es, final);
    case ES_AVC:    return avc_next(es, final);
    case ES_ATRACX: return atx_next(es, final);
    default:        return es->len;   /* one AU per PES payload */
    }
}

/* ---------------------------------------------------------------------------
 * ES memory
 * -----------------------------------------------------------------------*/

/* Where a record of `total` bytes can go: its offset, -1 when not now, -2 never. */
static s64 es_alloc(DmuxEsSlot* es, u32 total)
{
    if (total > es->memSize) return -2;
    if (es->qCount == AU_QMAX) return -1;
    if (es->qCount == 0) { es->wr = 0; return 0; }
    const u32 tail = es->q[es->qHead].off;
    if (es->wr > tail) {                              /* [tail, wr) in use */
        if (es->wr + total <= es->memSize) return es->wr;
        if (total <= tail) return 0;                  /* wrap */
        return -1;
    }
    return es->wr + total <= tail ? (s64)es->wr : -1; /* wrapped: [wr, tail) free */
}

static void write_ts(u32 ea, u64 ts)
{
    vm_write32(ea + 0, (u32)(ts >> 32));
    vm_write32(ea + 4, (u32)ts);
}

/* Move the complete AU at stage[0..len) into ES memory and announce it.
 * Lock held; it is dropped while waiting for room and around the callback.
 * Returns 0, or -1 when the ES went away (or was reset) meanwhile. */
static int es_push(u32 i, u32 e, u32 len, u32 epoch)
{
    DmuxEsSlot* es = &s_es[e];
    const u32 total = (AU_HEAD + len + 0x7Fu) & ~0x7Fu;
    s64 off;
    int waited = 0;
    while ((off = es_alloc(es, total)) == -1) {
        if (!waited++ && (dmux_trace() || es->fullWaits++ < 2))
            printf("[cellDmux] es %u full (%u AUs held, %u taken), waiting for ReleaseAu\n",
                   e, es->qCount, es->qGot);
        SleepConditionVariableSRW(&s_cv, &s_lock, INFINITE, 0);
        if (s_dmux[i].stop || !es->in_use || es->dmux != i || es->epoch != epoch)
            return -1;
    }
    u64 pts, dts;
    take_ts(es, &pts, &dts);
    const int rap = es->rap;
    if (off == -2) {
        printf("[cellDmux] es %u: an AU of %u bytes does not fit its 0x%X bytes of memory; dropped\n",
               e, len, es->memSize);
        es->dropped++;
        stage_drop(es, len);
        es->seenPic = es->rap = 0;
        return 0;
    }

    const u32 rec = es->memAddr + (u32)off, au = rec + AU_HEAD;
    const u64 ud = s_dmux[i].sUserData;
    vm_memcpy_to(au, es->stage, len);
    vm_memset(rec, 0, AU_HEAD);
    vm_write32(rec + 0x00, au);                       /* CellDmuxAuInfoEx */
    vm_write32(rec + 0x04, len);
    vm_write8 (rec + 0x0C, (u8)(rap != 0));
    vm_write64(rec + 0x10, ud);
    write_ts(rec + 0x18, pts);
    write_ts(rec + 0x20, dts);
    vm_write32(rec + 0x40, au);                       /* CellDmuxAuInfo */
    vm_write32(rec + 0x44, len);
    vm_write32(rec + 0x48, len);                      /* auMaxSize */
    vm_write64(rec + 0x50, ud);
    write_ts(rec + 0x58, pts);
    write_ts(rec + 0x60, dts);

    AuRec* r = &es->q[(es->qHead + es->qCount) % AU_QMAX];
    r->off = (u32)off;
    r->total = total;
    es->qCount++;
    es->wr = (u32)off + total;
    es->auTotal++;
    stage_drop(es, len);
    es->seenPic = es->rap = 0;

    if (dmux_trace() || es->auTotal <= 3 || es->auTotal % 1000 == 0)
        printf("[cellDmux] es %u %s AU #%u: %u bytes at 0x%08X pts=%lld dts=%lld%s (held %u)\n",
               e, k_kind_name[es->kind], es->auTotal, len, au,
               pts == TS_NONE ? -1ll : (long long)pts, dts == TS_NONE ? -1ll : (long long)dts,
               rap ? " rap" : "", es->qCount);
    notify_es(i, e, CELL_DMUX_ES_MSG_TYPE_AU_FOUND, ud);
    return (s_dmux[i].stop || !s_es[e].in_use || s_es[e].dmux != i || s_es[e].epoch != epoch) ? -1 : 0;
}

/* Push out every complete AU of ES e (and with `final` the partial one). Lock held. */
static void es_drain(u32 i, u32 e, int final)
{
    const u32 epoch = s_es[e].epoch;
    for (;;) {
        DmuxEsSlot* es = &s_es[e];
        if (s_dmux[i].stop || !es->in_use || es->dmux != i || es->epoch != epoch)
            return;
        const u32 len = es_next_au(es, final);
        if (!len || es_push(i, e, len, epoch) < 0)
            return;
    }
}

/* ---------------------------------------------------------------------------
 * Program stream parsing
 * -----------------------------------------------------------------------*/

static int es_matches(const DmuxEsSlot* es, u32 i, u8 sid, u8 sub)
{
    if (!es->in_use || es->dmux != i) return 0;
    if (sid == 0xBD) return es->fid[0] == 0xBD && es->fid[1] == sub;
    return es->fid[0] == sid;
}

/* One PES packet: stream id sid, the bytes after its length field. Lock held. */
static void dmux_pes(u32 i, u8 sid, const u8* b, u32 n)
{
    if (n < 3 || (b[0] & 0xC0) != 0x80)               /* PAMF is MPEG-2 PES only */
        return;
    const u32 hl = b[2];
    if (3 + hl > n) return;
    u64 pts = TS_NONE, dts = TS_NONE;
    if ((b[1] & 0x80) && hl >= 5) pts = pes_ts(b + 3);
    if ((b[1] & 0xC0) == 0xC0 && hl >= 10) dts = pes_ts(b + 8);
    const u8* p = b + 3 + hl;
    u32 len = n - 3 - hl;
    u8 sub = 0;
    u32 ptr = 0;
    if (sid == 0xBD) {
        if (len < 4) return;
        sub = p[0];
        ptr = be16(p + 2);
        p += 4;
        len -= 4;
    }
    int e = -1;
    for (int k = 0; k < CELL_DMUX_MAX_ES; k++)
        if (es_matches(&s_es[k], i, sid, sub)) { e = k; break; }
    if (e < 0) return;
    DmuxEsSlot* es = &s_es[e];

    if (es->kind == ES_ATRACX) {
        /* Sync on the AU the private header points at; the PTS is that AU's. */
        if (!es->synced) {
            if (ptr == 0xFFFFu || ptr >= len) return;
            p += ptr;
            len -= ptr;
            ptr = 0;
            es->synced = 1;
        }
        if (pts != TS_NONE && ptr != 0xFFFFu)
            add_mark(es, (s64)es->len + ptr, pts, dts);
    } else {
        if (es->kind != ES_M2V && es->kind != ES_AVC)
            es->synced = 1;                            /* one AU per PES payload */
        if (pts != TS_NONE)
            add_mark(es, (s64)es->len, pts, dts);
    }
    if (stage_append(es, p, len) < 0) {
        printf("[cellDmux] es %d: out of host memory for the stage\n", e);
        stage_clear(es);
        return;
    }
    es_drain(i, (u32)e, 0);
}

/* One 2048-byte pack (or what is left of the stream). Lock held. */
static void dmux_pack(u32 i, u32 ea, u32 n)
{
    DmuxSlot* d = &s_dmux[i];
    const u8* pk = vm_ptr8(ea);
    d->packs++;
    u32 pos;
    if (n >= 14 && be32(pk) == 0x000001BAu && (pk[4] & 0xC0) == 0x40) pos = 14u + (pk[13] & 7u);
    else if (n >= 12 && be32(pk) == 0x000001BAu && (pk[4] & 0xF0) == 0x20) pos = 12;
    else {
        if (d->badPacks++ < 4)
            printf("[cellDmux] no pack header at 0x%08X (%02X %02X %02X %02X); skipped\n",
                   ea, pk[0], pk[1], pk[2], pk[3]);
        return;
    }
    while (pos + 4 <= n) {
        if (pk[pos] || pk[pos + 1] || pk[pos + 2] != 1) break;   /* the rest is stuffing */
        const u8 sid = pk[pos + 3];
        if (sid == 0xB9) {                                         /* program end code */
            printf("[cellDmux] program end code\n");
            notify_dmux(i, CELL_DMUX_MSG_TYPE_PROG_END_CODE, d->sUserData);
            pos += 4;
            continue;
        }
        if (sid == 0xBA || pos + 6 > n) break;
        const u32 plen = be16(pk + pos + 4);
        const u32 end = pos + 6 + plen > n ? n : pos + 6 + plen;
        if ((sid >= 0xE0 && sid <= 0xEF) || sid == 0xBD)
            dmux_pes(i, sid, pk + pos + 6, end - pos - 6);
        if (d->stop) return;
        pos = end;
    }
}

static DWORD WINAPI dmux_worker(LPVOID p)
{
    const u32 i = (u32)(uintptr_t)p;
    DmuxSlot* d = &s_dmux[i];
    AcquireSRWLockExclusive(&s_lock);
    while (!d->stop) {
        if (d->busy && d->sPos < d->sSize) {
            const u32 at = d->sAddr + d->sPos;
            const u32 n = d->sSize - d->sPos < PACK_SIZE ? d->sSize - d->sPos : PACK_SIZE;
            d->sPos += n;
            dmux_pack(i, at, n);
            continue;
        }
        if (d->busy) {                                 /* the stream is used up */
            notify_dmux(i, CELL_DMUX_MSG_TYPE_DEMUX_DONE, d->sUserData);
            d->busy = 0;
            WakeAllConditionVariable(&s_cv);
            continue;
        }
        int e = 0;
        while (e < CELL_DMUX_MAX_ES && !(s_es[e].in_use && s_es[e].dmux == i && s_es[e].flushReq)) e++;
        if (e < CELL_DMUX_MAX_ES) {
            s_es[e].flushReq = 0;
            es_drain(i, (u32)e, 1);
            if (s_es[e].in_use && s_es[e].dmux == i) stage_clear(&s_es[e]);   /* a partial frame stays unused */
            printf("[cellDmux] es %d flushed: %u AUs in all, %u held\n", e, s_es[e].auTotal, s_es[e].qCount);
            notify_es(i, (u32)e, CELL_DMUX_ES_MSG_TYPE_FLUSH_DONE, 0);
            continue;
        }
        SleepConditionVariableSRW(&s_cv, &s_lock, INFINITE, 0);
    }
    ReleaseSRWLockExclusive(&s_lock);
    return 0;
}

/* ---------------------------------------------------------------------------
 * Demuxer lifecycle
 * -----------------------------------------------------------------------*/

/* cellDmuxQueryAttr(const CellDmuxType*, CellDmuxAttr*): { be32 memSize, demuxerVerUpper, demuxerVerLower }. */
s32 cellDmuxQueryAttr(const CellDmuxType* type, void* attr)
{
    if (!type || !attr)
        return (s32)CELL_DMUX_ERROR_ARG;
    const u32 ea = (u32)(uintptr_t)attr;
    vm_write32(ea + 0, DMUX_MEM_SIZE);
    vm_write32(ea + 4, 0x00010000);
    vm_write32(ea + 8, 0);
    return CELL_OK;
}

/* cellDmuxQueryEsAttr(const CellDmuxType*, const CellCodecEsFilterId*, const void* esSpecificInfo,
 * CellDmuxEsAttr*): { be32 memSize }. */
s32 cellDmuxQueryEsAttr(const CellDmuxType* type, const void* esFilterId, const void* esSpecificInfo, void* esAttr)
{
    (void)esSpecificInfo;
    if (!type || !esFilterId || !esAttr)
        return (s32)CELL_DMUX_ERROR_ARG;
    const u32 major = vm_read32((u32)(uintptr_t)esFilterId);
    u32 size = !dmux_pamf_mode() ? DMUX_ES_MEM_NULL : major >= 0xE0 ? DMUX_ES_MEM_VIDEO : DMUX_ES_MEM_AUDIO;
    { const char* e = dmux_pamf_mode() ? getenv(major >= 0xE0 ? "PS3_DMUX_ES_MEM_VIDEO" : "PS3_DMUX_ES_MEM_AUDIO") : NULL;
      if (e && *e) size = (u32)strtoul(e, NULL, 0); }
    printf("[cellDmux] QueryEsAttr(filter %02X) -> memSize 0x%X\n", major, size);
    vm_write32((u32)(uintptr_t)esAttr, size);
    return CELL_OK;
}

/* Open and OpenEx differ only in the resource struct; both begin { be32 memAddr, be32 memSize }. */
static s32 dmux_open(const CellDmuxType* type, const void* res, const void* cb, CellDmuxHandle* handle,
                     const char* who)
{
    if (!type || !res || !cb || !handle)
        return (s32)CELL_DMUX_ERROR_ARG;
    const u32 res_ea = (u32)(uintptr_t)res, cb_ea = (u32)(uintptr_t)cb;
    const u32 memAddr = vm_read32(res_ea + 0), memSize = vm_read32(res_ea + 4);
    if (!memAddr || memSize < DMUX_MSG_ES(CELL_DMUX_MAX_ES))
        return (s32)CELL_DMUX_ERROR_ARG;
    const int pamf = dmux_pamf_mode();

    AcquireSRWLockExclusive(&s_lock);
    int i = 0;
    while (i < CELL_DMUX_MAX_HANDLES && s_dmux[i].in_use) i++;
    if (i == CELL_DMUX_MAX_HANDLES) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_BUSY; }
    DmuxSlot* d = &s_dmux[i];
    memset(d, 0, sizeof *d);
    d->in_use = 1;
    d->nullMode = !pamf;
    d->streamType = vm_read32((u32)(uintptr_t)type);
    d->cbFunc = vm_read32(cb_ea + 0);
    d->cbArg = vm_read32(cb_ea + 4);
    d->memAddr = memAddr;
    ReleaseSRWLockExclusive(&s_lock);
    d->thread = CreateThread(NULL, 256 * 1024, dmux_worker, (LPVOID)(uintptr_t)i, 0, NULL);

    vm_write32((u32)(uintptr_t)handle, DMUX_HANDLE_BASE + (u32)i);
    printf("[cellDmux] %s(streamType=%u, mem=0x%08X/0x%X, cb=0x%08X) -> handle 0x%08X (%s)\n",
           who, d->streamType, memAddr, memSize, d->cbFunc, DMUX_HANDLE_BASE + (u32)i,
           pamf ? "PAMF" : "null demuxer");
    return CELL_OK;
}

/* cellDmuxOpen(const CellDmuxType*, const CellDmuxResource*, const CellDmuxCb*, CellDmuxHandle*). */
s32 cellDmuxOpen(const CellDmuxType* type, const CellDmuxResource* res, const void* cb, CellDmuxHandle* handle)
{
    return dmux_open(type, res, cb, handle, "Open");
}

/* cellDmuxOpenEx(const CellDmuxType*, const CellDmuxResourceEx*, const CellDmuxCb*, CellDmuxHandle*). */
s32 cellDmuxOpenEx(const CellDmuxType* type, const void* resEx, const void* cb, CellDmuxHandle* handle)
{
    return dmux_open(type, resEx, cb, handle, "OpenEx");
}

static void es_free(DmuxEsSlot* es)
{
    free(es->stage);
    es->stage = NULL;
    es->cap = 0;
    stage_clear(es);
    es->in_use = 0;
    es->epoch++;
}

s32 cellDmuxClose(CellDmuxHandle handle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int i = dmux_slot(handle);
    if (i < 0) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_ARG; }
    s_dmux[i].stop = 1;
    WakeAllConditionVariable(&s_cv);
    HANDLE th = s_dmux[i].thread;
    ReleaseSRWLockExclusive(&s_lock);
    if (th) { WaitForSingleObject(th, INFINITE); CloseHandle(th); }

    AcquireSRWLockExclusive(&s_lock);
    for (int e = 0; e < CELL_DMUX_MAX_ES; e++)
        if (s_es[e].in_use && s_es[e].dmux == (u32)i) es_free(&s_es[e]);
    const u32 packs = s_dmux[i].packs;
    s_dmux[i].in_use = 0;
    ReleaseSRWLockExclusive(&s_lock);
    printf("[cellDmux] Close(handle=0x%08X) after %u packs\n", handle, packs);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Data feeding
 * -----------------------------------------------------------------------*/

/* cellDmuxSetStream(handle, streamAddress, streamSize, discontinuity, userData). The worker demuxes it and
 * hands it back with DEMUX_DONE, userData in supplementalInfo; the null demuxer hands it back at once. BUSY
 * while the previous one has not been handed back, as on hardware. */
s32 cellDmuxSetStream(CellDmuxHandle handle, u32 streamAddr, u32 streamSize, b8 discontinuity, u64 userData)
{
    AcquireSRWLockExclusive(&s_lock);
    const int i = dmux_slot(handle);
    if (i < 0) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_ARG; }
    DmuxSlot* d = &s_dmux[i];
    if (d->busy) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_BUSY; }
    d->busy = 1;
    d->sAddr = streamAddr;
    d->sSize = d->nullMode ? 0 : streamSize;
    d->sPos = 0;
    d->sUserData = userData;
    WakeAllConditionVariable(&s_cv);
    ReleaseSRWLockExclusive(&s_lock);
    { static unsigned n; if (n++ < 4 || (n & 1023) == 0 || dmux_trace())
        printf("[cellDmux] SetStream#%u(handle=0x%08X, addr=0x%X, size=%u, discont=%d, userData=0x%llX)\n",
               n, handle, streamAddr, streamSize, discontinuity, (unsigned long long)userData); }
    return CELL_OK;
}

/* Stop demuxing the current stream; it still gets its DEMUX_DONE, which the worker delivers next. */
s32 cellDmuxResetStream(CellDmuxHandle handle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int i = dmux_slot(handle);
    if (i >= 0) {
        s_dmux[i].sPos = s_dmux[i].sSize;
        WakeAllConditionVariable(&s_cv);
    }
    ReleaseSRWLockExclusive(&s_lock);
    return i >= 0 ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

s32 cellDmuxResetStreamAndWaitDone(CellDmuxHandle handle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int i = dmux_slot(handle);
    if (i < 0) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_ARG; }
    s_dmux[i].sPos = s_dmux[i].sSize;
    WakeAllConditionVariable(&s_cv);
    while (s_dmux[i].in_use && s_dmux[i].busy && !s_dmux[i].stop)
        SleepConditionVariableSRW(&s_cv, &s_lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&s_lock);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * ES management
 * -----------------------------------------------------------------------*/

/* The kind of ES a filter id selects: video by stream id (E0+n; AVC has supplementalInfo1 = 1, as
 * cellPamfStreamTypeToEsFilterId writes it), private stream 1 by sub stream id (filterIdMinor). */
static int es_kind(const u32 fid[4])
{
    if (fid[0] >= 0xE0 && fid[0] <= 0xEF) return fid[2] == 1 ? ES_AVC : ES_M2V;
    if (fid[1] < 0x10) return ES_ATRACX;
    if (fid[1] >= 0x20 && fid[1] < 0x30) return ES_USER;
    if (fid[1] >= 0x30 && fid[1] < 0x40) return ES_AC3;
    return ES_LPCM;
}

/* cellDmuxEnableEs(handle, const CellCodecEsFilterId*, const CellDmuxEsResource*, const CellDmuxEsCb*,
 * const void* esSpecificInfo, CellDmuxEsHandle*). */
s32 cellDmuxEnableEs(CellDmuxHandle handle, const void* esFilterId, const CellDmuxEsResource* esRes,
                     const void* esCb, const void* esSpecificInfo, CellDmuxEsHandle* esHandle)
{
    (void)esSpecificInfo;
    if (!esFilterId || !esRes || !esCb || !esHandle)
        return (s32)CELL_DMUX_ERROR_ARG;
    const u32 fid = (u32)(uintptr_t)esFilterId, res = (u32)(uintptr_t)esRes, cb = (u32)(uintptr_t)esCb;

    AcquireSRWLockExclusive(&s_lock);
    const int d = dmux_slot(handle);
    int e = 0;
    while (e < CELL_DMUX_MAX_ES && s_es[e].in_use) e++;
    if (d < 0 || e == CELL_DMUX_MAX_ES) {
        ReleaseSRWLockExclusive(&s_lock);
        return (s32)(d < 0 ? CELL_DMUX_ERROR_ARG : CELL_DMUX_ERROR_BUSY);
    }
    DmuxEsSlot* es = &s_es[e];
    const u32 epoch = es->epoch;
    memset(es, 0, sizeof *es);
    es->epoch = epoch + 1;
    es->in_use = 1;
    es->dmux = (u32)d;
    es->cbFunc = vm_read32(cb + 0);
    es->cbArg = vm_read32(cb + 4);
    es->memAddr = vm_read32(res + 0);
    es->memSize = vm_read32(res + 4);
    for (int k = 0; k < 4; k++) es->fid[k] = vm_read32(fid + 4u * (u32)k);
    es->kind = es_kind(es->fid);
    ReleaseSRWLockExclusive(&s_lock);

    vm_write32((u32)(uintptr_t)esHandle, DMUX_ES_BASE + (u32)e);
    printf("[cellDmux] EnableEs(handle=0x%08X, filter=%02X/%02X/%02X/%02X %s, mem=0x%08X/0x%X) -> es 0x%08X\n",
           handle, es->fid[0], es->fid[1], es->fid[2], es->fid[3], k_kind_name[es->kind],
           es->memAddr, es->memSize, DMUX_ES_BASE + (u32)e);
    return CELL_OK;
}

s32 cellDmuxDisableEs(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int e = es_slot(esHandle);
    if (e >= 0) {
        printf("[cellDmux] DisableEs(es=0x%08X): %u AUs, %u dropped\n", esHandle, s_es[e].auTotal, s_es[e].dropped);
        es_free(&s_es[e]);
        WakeAllConditionVariable(&s_cv);
    }
    ReleaseSRWLockExclusive(&s_lock);
    return e >= 0 ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

/* Drop the AU being collected and every AU held. */
s32 cellDmuxResetEs(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int e = es_slot(esHandle);
    if (e >= 0) {
        stage_clear(&s_es[e]);
        s_es[e].qHead = s_es[e].qCount = s_es[e].qGot = 0;
        s_es[e].flushReq = 0;
        s_es[e].epoch++;
        WakeAllConditionVariable(&s_cv);
    }
    ReleaseSRWLockExclusive(&s_lock);
    return e >= 0 ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

/* The AU being collected comes out as the last one, then FLUSH_DONE -- after the current stream. */
s32 cellDmuxFlushEs(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int e = es_slot(esHandle);
    if (e >= 0) {
        s_es[e].flushReq = 1;
        WakeAllConditionVariable(&s_cv);
    }
    ReleaseSRWLockExclusive(&s_lock);
    printf("[cellDmux] FlushEs(es=0x%08X)%s\n", esHandle, e >= 0 ? "" : " -- unknown ES");
    return e >= 0 ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

/* ---------------------------------------------------------------------------
 * AU retrieval
 * -----------------------------------------------------------------------*/

/* GetAu / PeekAu (esHandle, const CellDmuxAuInfo** auInfo, void** auSpecificInfo) and the Ex forms: the
 * oldest AU not yet taken; Get takes it (ReleaseAu then frees the oldest taken), Peek does not. */
static s32 dmux_get(CellDmuxEsHandle esHandle, void* auInfo, void* auSpecificInfo, int ex, int take)
{
    AcquireSRWLockExclusive(&s_lock);
    const int e = es_slot(esHandle);
    if (e < 0) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_ARG; }
    DmuxEsSlot* es = &s_es[e];
    if (es->qGot >= es->qCount) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_EMPTY; }
    const u32 rec = es->memAddr + es->q[(es->qHead + es->qGot) % AU_QMAX].off;
    if (take) es->qGot++;
    ReleaseSRWLockExclusive(&s_lock);
    if (auInfo) vm_write32((u32)(uintptr_t)auInfo, ex ? rec : rec + 0x40);
    if (auSpecificInfo) vm_write32((u32)(uintptr_t)auSpecificInfo, rec + 0x30);
    return CELL_OK;
}

s32 cellDmuxGetAu(CellDmuxEsHandle esHandle, void* auInfo, void* auSpecificInfo)
{
    return dmux_get(esHandle, auInfo, auSpecificInfo, 0, 1);
}

s32 cellDmuxPeekAu(CellDmuxEsHandle esHandle, void* auInfo, void* auSpecificInfo)
{
    return dmux_get(esHandle, auInfo, auSpecificInfo, 0, 0);
}

s32 cellDmuxGetAuEx(CellDmuxEsHandle esHandle, void* auInfoEx, void* auSpecificInfo)
{
    return dmux_get(esHandle, auInfoEx, auSpecificInfo, 1, 1);
}

s32 cellDmuxPeekAuEx(CellDmuxEsHandle esHandle, void* auInfoEx, void* auSpecificInfo)
{
    return dmux_get(esHandle, auInfoEx, auSpecificInfo, 1, 0);
}

/* Free the oldest AU taken with GetAu. SEQ when none is. */
s32 cellDmuxReleaseAu(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int e = es_slot(esHandle);
    s32 rc = (s32)CELL_DMUX_ERROR_ARG;
    if (e >= 0) {
        DmuxEsSlot* es = &s_es[e];
        if (!es->qGot) {
            rc = (s32)CELL_DMUX_ERROR_SEQ;
        } else {
            es->qHead = (es->qHead + 1) % AU_QMAX;
            es->qCount--;
            es->qGot--;
            WakeAllConditionVariable(&s_cv);
            rc = CELL_OK;
        }
    }
    ReleaseSRWLockExclusive(&s_lock);
    return rc;
}
