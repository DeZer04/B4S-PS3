/*
 * ps3recomp -- cellDmux's PAMF demuxer through the guest API, on a synthetic stream
 *
 * B4S. No game data: the test muxes its own program stream the way PAMF files
 * are laid out (2048-byte MPEG-2 PS packs, one PES each; MPEG-2 video on E0 with
 * a PTS/DTS only where an I picture starts; ATRAC3plus on private stream 1 with
 * the 4-byte header whose be16 points at the first AU starting in the packet, and
 * a PTS for that AU), feeds it through SetStream in chunks, and takes the AUs
 * back with GetAu/ReleaseAu from the main thread while the demuxer's worker
 * thread finds them -- with ES memory small enough that the worker has to wait
 * for ReleaseAu and the records wrap round it.
 *
 * Checks:
 *   - every video AU is exactly one picture with the sequence/GOP headers
 *     before it, in order, the last one (no start code after it) out by FlushEs;
 *   - every ATRAC3plus AU is one 1032-byte frame with its header, in order;
 *   - PTS/DTS where the stream has them, CODEC_TS_INVALID elsewhere; isRap on
 *     the AUs with a sequence header;
 *   - AuInfo and AuInfoEx carry the same address/size/userData;
 *   - one DEMUX_DONE per SetStream (BUSY while one is out), one FLUSH_DONE per
 *     FlushEs, ReleaseAu before GetAu is SEQ;
 *   - PS3_DMUX=null: the old null demuxer (no AU, DEMUX_DONE per stream).
 *
 *   cc -std=gnu17 -O1 -I include -o test_dmux_pamf libs/codec/tests/test_dmux_pamf.c \
 *      runtime/platform/win32_compat.c -lpthread -ldl
 *   ./test_dmux_pamf [null]
 */
#include "../cellDmux.c"

#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

/* Guest layout */
#define MEM_SIZE    (64u << 20)
#define G_TYPE      0x10000u
#define G_RES       0x10010u
#define G_CB        0x10020u
#define G_ESCB      0x10030u
#define G_FID_V     0x10040u
#define G_FID_A     0x10050u
#define G_ESRES_V   0x10060u
#define G_ESRES_A   0x10068u
#define G_ATTR      0x10070u
#define G_HANDLE    0x10080u
#define G_ESH_V     0x10084u
#define G_ESH_A     0x10088u
#define G_AUPTR     0x10090u
#define G_SPECPTR   0x10094u
#define G_DMUXMEM   0x00100000u
#define G_ESMEM_V   0x00200000u
#define G_ESMEM_A   0x00400000u
#define G_STREAM    0x01000000u
#define CB_DMUX     0x00001000u
#define CB_ES       0x00001010u
#define ES_MEM_V    0x40000u      /* 256 KB: a few pictures, so the worker waits and wraps */
#define ES_MEM_A    0x2000u       /* 8 KB: six ATRAC3plus records */

/* ---- the reference stream ---- */
typedef struct { u8* p; u32 n, cap; } Buf;
static void put(Buf* b, const void* p, u32 n)
{
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 4096; b->p = realloc(b->p, b->cap); }
    memcpy(b->p + b->n, p, n);
    b->n += n;
}
static void put8(Buf* b, u8 v) { put(b, &v, 1); }

typedef struct { u32 off, len; u64 pts, dts; int rap; } RefAu;
#define NPIC 40
#define NATX 120
static RefAu s_vref[NPIC], s_aref[NATX];
static Buf s_ves, s_aes, s_ps;
static u32 s_rng = 12345;
static u8 rnd(void) { s_rng = s_rng * 1103515245u + 12345u; return (u8)(s_rng >> 16); }

static void make_es(void)
{
    /* Video: GOPs of IBBPBBPBB.. (decode order I P B B ...), I pictures with sequence + GOP headers. */
    for (int i = 0; i < NPIC; i++) {
        RefAu* r = &s_vref[i];
        r->off = s_ves.n;
        const int type = (i % 10 == 0) ? 1 : (i % 3 == 1) ? 2 : 3;
        if (type == 1) {
            static const u8 seq[] = { 0, 0, 1, 0xB3, 0x50, 0x02, 0xD0, 0x34, 0xFF, 0xFF, 0xE0, 0x18 };
            static const u8 gop[] = { 0, 0, 1, 0xB8, 0x00, 0x08, 0x00, 0x00 };
            put(&s_ves, seq, sizeof seq);
            put(&s_ves, gop, sizeof gop);
        }
        const u8 pic[] = { 0, 0, 1, 0x00, (u8)(i >> 2), (u8)(((i & 3) << 6) | (type << 3)), 0xFF, 0xF8 };
        put(&s_ves, pic, sizeof pic);
        const u32 slices = 1 + (u32)(rnd() % 4);
        for (u32 s = 0; s < slices; s++) {
            const u8 sl[] = { 0, 0, 1, (u8)(1 + s) };
            put(&s_ves, sl, sizeof sl);
            /* I pictures span many packs; no 00 00 0x in the payload */
            const u32 n = (type == 1 ? 9000u : 300u) + (u32)(rnd() % 3000);
            for (u32 k = 0; k < n; k++) { u8 v = rnd(); put8(&s_ves, v ? v : 0x55); }
        }
        if (i == NPIC - 1) { static const u8 end[] = { 0, 0, 1, 0xB7 }; put(&s_ves, end, sizeof end); }
        r->len = s_ves.n - r->off;
        r->rap = type == 1;
        r->pts = r->dts = TS_NONE;
        if (type == 1) { r->pts = 90000u + (u64)i * 3003u; r->dts = r->pts - 3003u; }
    }
    /* ATRAC3plus: 2-channel 48 kHz frames of 1024 bytes after the 8-byte header. */
    for (int i = 0; i < NATX; i++) {
        RefAu* r = &s_aref[i];
        r->off = s_aes.n;
        static const u8 hdr[] = { 0x0F, 0xD0, 0x48, 0x7F, 0, 0, 0, 0 };
        put(&s_aes, hdr, sizeof hdr);
        for (u32 k = 0; k < 1024; k++) put8(&s_aes, rnd());
        r->len = 1032;
        r->pts = r->dts = TS_NONE;   /* filled in by the muxer: the AU its PES points at */
        r->rap = 0;
    }
}

static void put_ts(Buf* b, u8 tag, u64 ts)
{
    put8(b, (u8)(tag << 4 | ((ts >> 29) & 0x0E) | 1));
    put8(b, (u8)(ts >> 22));
    put8(b, (u8)(((ts >> 14) & 0xFE) | 1));
    put8(b, (u8)(ts >> 7));
    put8(b, (u8)(((ts << 1) & 0xFE) | 1));
}

static void pack_header(Buf* b)
{
    static const u8 ph[] = { 0, 0, 1, 0xBA, 0x44, 0, 4, 0, 4, 1, 0x01, 0x89, 0xC3, 0xF8 };
    put(b, ph, sizeof ph);
}

/* One pack holding one PES: header bytes `hd` (flags + optional PTS/DTS), then payload, then padding PES. */
static void emit_pack(u8 sid, const u8* hd, u32 hdn, const u8* pay, u32 payn)
{
    const u32 start = s_ps.n;
    pack_header(&s_ps);
    const u32 plen = 3 + (hdn ? hdn - 1 : 0) + payn;
    const u8 pes[] = { 0, 0, 1, sid, (u8)(plen >> 8), (u8)plen, 0x81, hdn ? hd[0] : 0x00, (u8)(hdn ? hdn - 1 : 0) };
    put(&s_ps, pes, sizeof pes);
    if (hdn) put(&s_ps, hd + 1, hdn - 1);
    put(&s_ps, pay, payn);
    const u32 used = s_ps.n - start;
    CHECK(used <= PACK_SIZE);
    if (PACK_SIZE - used >= 6) {                       /* padding stream */
        const u32 pad = PACK_SIZE - used - 6;
        const u8 ph[] = { 0, 0, 1, 0xBE, (u8)(pad >> 8), (u8)pad };
        put(&s_ps, ph, sizeof ph);
        for (u32 k = 0; k < pad; k++) put8(&s_ps, 0xFF);
    } else {
        for (u32 k = used; k < PACK_SIZE; k++) put8(&s_ps, 0xFF);
    }
}

static void make_ps(void)
{
    u32 vpos = 0, apos = 0, nv = 0;
    int vi = 0, ai = 0;                                /* next picture / frame that may start */
    while (vpos < s_ves.n || apos < s_aes.n) {
        /* three video packs per audio pack */
        if (vpos < s_ves.n && (nv % 4 != 3 || apos >= s_aes.n)) {
            nv++;
            u8 hd[1 + 10];
            u32 hdn = 0;
            u32 room = PACK_SIZE - 14 - 9;
            /* A PTS when an I picture starts in this packet. */
            while (vi < NPIC && s_vref[vi].off < vpos) vi++;
            if (vi < NPIC && s_vref[vi].off >= vpos && s_vref[vi].off < vpos + room - 10 && s_vref[vi].pts != TS_NONE) {
                hd[0] = 0xC0;
                Buf t = { 0 };
                put_ts(&t, 3, s_vref[vi].pts);
                put_ts(&t, 1, s_vref[vi].dts);
                memcpy(hd + 1, t.p, 10);
                free(t.p);
                hdn = 11;
                room -= 10;
            }
            const u32 n = s_ves.n - vpos < room ? s_ves.n - vpos : room;
            if (hdn) s_vref[vi].rap |= 2;              /* its PTS is in the stream */
            emit_pack(0xE0, hd, hdn, s_ves.p + vpos, n);
            vpos += n;
        } else {
            nv++;
            u32 room = PACK_SIZE - 14 - 9 - 5 - 4;
            const u32 n = s_aes.n - apos < room ? s_aes.n - apos : room;
            /* the first frame that starts in [apos, apos+n) */
            while (ai < NATX && s_aref[ai].off < apos) ai++;
            u32 ptr = 0xFFFF;
            u8 hd[6];
            u32 hdn = 0;
            if (ai < NATX && s_aref[ai].off < apos + n) {
                ptr = s_aref[ai].off - apos;
                s_aref[ai].pts = s_aref[ai].dts = 80000u + (u64)ai * 3840u;
                Buf t = { 0 };
                put_ts(&t, 2, s_aref[ai].pts);
                hd[0] = 0x80;
                memcpy(hd + 1, t.p, 5);
                free(t.p);
                hdn = 6;
            }
            u8 pay[PACK_SIZE];
            pay[0] = 0x00; pay[1] = 0x00; pay[2] = (u8)(ptr >> 8); pay[3] = (u8)ptr;
            memcpy(pay + 4, s_aes.p + apos, n);
            emit_pack(0xBD, hd, hdn, pay, n + 4);
            apos += n;
        }
    }
    /* An I picture that was not the first picture to start in its packet has no PTS in the stream. */
    for (int i = 0; i < NPIC; i++) {
        if (s_vref[i].pts != TS_NONE && !(s_vref[i].rap & 2)) s_vref[i].pts = s_vref[i].dts = TS_NONE;
        s_vref[i].rap &= 1;
    }
}

/* ---- the guest callbacks ---- */
static pthread_mutex_t s_mx = PTHREAD_MUTEX_INITIALIZER;
static int s_demux_done, s_flush_done, s_au_found, s_prog_end, s_bad_msg;
static u64 s_done_ud;

static void fake_guest_call(uint32_t opd, uint64_t a0, uint64_t a1, uint64_t a2,
                            uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7)
{
    (void)a4; (void)a5; (void)a6; (void)a7;
    pthread_mutex_lock(&s_mx);
    if (opd == CB_DMUX) {
        const u32 type = vm_read32((u32)a1);
        if (a2 != 0xD0D0u || a0 != vm_read32(G_HANDLE)) s_bad_msg++;
        if (type == CELL_DMUX_MSG_TYPE_DEMUX_DONE) { s_demux_done++; s_done_ud = vm_read64((u32)a1 + 8); }
        else if (type == CELL_DMUX_MSG_TYPE_PROG_END_CODE) s_prog_end++;
        else s_bad_msg++;
    } else if (opd == CB_ES) {
        const u32 type = vm_read32((u32)a2);
        if (a3 != 0xE5E5u) s_bad_msg++;
        if (type == CELL_DMUX_ES_MSG_TYPE_AU_FOUND) s_au_found++;
        else if (type == CELL_DMUX_ES_MSG_TYPE_FLUSH_DONE) s_flush_done++;
        else s_bad_msg++;
    } else {
        s_bad_msg++;
    }
    pthread_mutex_unlock(&s_mx);
}
ps3_guest_caller_fn g_ps3_guest_caller = fake_guest_call;

static int get_locked(int* v) { pthread_mutex_lock(&s_mx); int x = *v; pthread_mutex_unlock(&s_mx); return x; }

static void nap(void) { struct timespec ts = { 0, 200000 }; nanosleep(&ts, NULL); }

static u64 rd_ts(u32 ea) { return ((u64)vm_read32(ea) << 32) | vm_read32(ea + 4); }

/* Take every AU an ES has, check it against the reference, release it. */
static int s_vgot, s_agot;
static void drain(u32 esh, const RefAu* ref, int nref, const Buf* es, int* got, const char* what)
{
    for (;;) {
        s32 r = cellDmuxGetAu(esh, (void*)(uintptr_t)G_AUPTR, (void*)(uintptr_t)G_SPECPTR);
        if (r == (s32)CELL_DMUX_ERROR_EMPTY) return;
        CHECK(r == CELL_OK);
        const u32 info = vm_read32(G_AUPTR);
        const u32 rec = info - 0x40;                   /* AuInfo sits 0x40 into the record, AuInfoEx at 0 */
        CHECK(vm_read32(G_SPECPTR) == rec + 0x30);
        const u32 addr = vm_read32(info + 0), size = vm_read32(info + 4);
        CHECK(*got < nref);
        const RefAu* e = &ref[*got];
        if (size != e->len || memcmp(vm_ptr8(addr), es->p + e->off, size) != 0) {
            printf("FAIL %s AU %d: %u bytes, expected %u\n", what, *got, size, e->len);
            exit(1);
        }
        CHECK(rd_ts(info + 0x18) == e->pts);
        CHECK(rd_ts(info + 0x20) == e->dts);
        CHECK(vm_read64(info + 0x10) == 0xABCDull);    /* userData of its stream */
        /* AuInfoEx */
        CHECK(vm_read32(rec + 0) == addr && vm_read32(rec + 4) == size);
        CHECK(vm_read8(rec + 0x0C) == (u8)e->rap);
        CHECK(rd_ts(rec + 0x18) == e->pts && vm_read64(rec + 0x10) == 0xABCDull);
        /* inside its ES memory */
        const u32 base = esh == vm_read32(G_ESH_V) ? G_ESMEM_V : G_ESMEM_A;
        const u32 size_es = esh == vm_read32(G_ESH_V) ? ES_MEM_V : ES_MEM_A;
        CHECK(rec >= base && addr + size <= base + size_es);
        (*got)++;
        CHECK(cellDmuxReleaseAu(esh) == CELL_OK);
    }
}

static void wait_until(int* counter, int want, u32 esv, u32 esa)
{
    for (int spin = 0; get_locked(counter) < want; spin++) {
        drain(esv, s_vref, NPIC, &s_ves, &s_vgot, "video");
        drain(esa, s_aref, NATX, &s_aes, &s_agot, "audio");
        CHECK(spin < 2000000);
        nap();
    }
}

int main(int argc, char** argv)
{
    const int null_mode = argc > 1 && strcmp(argv[1], "null") == 0;
    setenv("PS3_DMUX", null_mode ? "null" : "pamf", 1);
    vm_base = (uint8_t*)calloc(1, MEM_SIZE);
    ppu_vm_size = MEM_SIZE;
    make_es();
    make_ps();
    CHECK(s_ps.n % PACK_SIZE == 0 && s_ps.n + G_STREAM < MEM_SIZE);
    memcpy(vm_base + G_STREAM, s_ps.p, s_ps.n);

    vm_write32(G_TYPE, 1);                              /* streamType PAMF */
    vm_write32(G_RES + 0, G_DMUXMEM);
    vm_write32(G_RES + 4, 0x10000);
    vm_write32(G_CB + 0, CB_DMUX);
    vm_write32(G_CB + 4, 0xD0D0);
    vm_write32(G_ESCB + 0, CB_ES);
    vm_write32(G_ESCB + 4, 0xE5E5);
    void* type = (void*)(uintptr_t)G_TYPE;

    CHECK(cellDmuxQueryAttr(type, (void*)(uintptr_t)G_ATTR) == CELL_OK && vm_read32(G_ATTR) >= 0x120);
    CHECK(cellDmuxOpenEx(type, (void*)(uintptr_t)G_RES, (void*)(uintptr_t)G_CB,
                         (CellDmuxHandle*)(uintptr_t)G_HANDLE) == CELL_OK);
    const u32 h = vm_read32(G_HANDLE);

    /* filter ids as cellPamfStreamTypeToEsFilterId writes them: E0/0/0/0 for M2V, BD/00/0/0 for ATRAC3plus ch 0 */
    vm_write32(G_FID_V + 0, 0xE0); vm_write32(G_FID_V + 4, 0); vm_write32(G_FID_V + 8, 0); vm_write32(G_FID_V + 12, 0);
    vm_write32(G_FID_A + 0, 0xBD); vm_write32(G_FID_A + 4, 0); vm_write32(G_FID_A + 8, 0); vm_write32(G_FID_A + 12, 0);
    CHECK(cellDmuxQueryEsAttr(type, (void*)(uintptr_t)G_FID_V, NULL, (void*)(uintptr_t)G_ATTR) == CELL_OK);
    CHECK(vm_read32(G_ATTR) >= (null_mode ? 0x10000u : 0x400000u));
    vm_write32(G_ESRES_V + 0, G_ESMEM_V); vm_write32(G_ESRES_V + 4, ES_MEM_V);
    vm_write32(G_ESRES_A + 0, G_ESMEM_A); vm_write32(G_ESRES_A + 4, ES_MEM_A);
    CHECK(cellDmuxEnableEs(h, (void*)(uintptr_t)G_FID_V, (const CellDmuxEsResource*)(uintptr_t)G_ESRES_V,
                           (void*)(uintptr_t)G_ESCB, NULL, (CellDmuxEsHandle*)(uintptr_t)G_ESH_V) == CELL_OK);
    CHECK(cellDmuxEnableEs(h, (void*)(uintptr_t)G_FID_A, (const CellDmuxEsResource*)(uintptr_t)G_ESRES_A,
                           (void*)(uintptr_t)G_ESCB, NULL, (CellDmuxEsHandle*)(uintptr_t)G_ESH_A) == CELL_OK);
    const u32 esv = vm_read32(G_ESH_V), esa = vm_read32(G_ESH_A);
    CHECK(cellDmuxReleaseAu(esv) == (s32)CELL_DMUX_ERROR_SEQ);

    /* The stream in 64 KB chunks (the last shorter), each after the previous one's DEMUX_DONE. */
    const u32 chunk = 32 * PACK_SIZE;
    int streams = 0;
    for (u32 pos = 0; pos < s_ps.n; pos += chunk) {
        const u32 n = s_ps.n - pos < chunk ? s_ps.n - pos : chunk;
        CHECK(cellDmuxSetStream(h, G_STREAM + pos, n, pos == 0, 0xABCD) == CELL_OK);
        streams++;
        if (streams == 1) {                            /* the first one is still out */
            s32 r = cellDmuxSetStream(h, G_STREAM + pos, n, 0, 0xABCD);
            CHECK(r == (s32)CELL_DMUX_ERROR_BUSY || get_locked(&s_demux_done) >= 1);
        }
        wait_until(&s_demux_done, streams, esv, esa);
    }
    CHECK(s_done_ud == 0xABCD);
    CHECK(cellDmuxFlushEs(esv) == CELL_OK);
    CHECK(cellDmuxFlushEs(esa) == CELL_OK);
    wait_until(&s_flush_done, 2, esv, esa);
    drain(esv, s_vref, NPIC, &s_ves, &s_vgot, "video");
    drain(esa, s_aref, NATX, &s_aes, &s_agot, "audio");

    CHECK(get_locked(&s_bad_msg) == 0);
    if (null_mode) {
        CHECK(s_vgot == 0 && s_agot == 0 && get_locked(&s_au_found) == 0);
    } else {
        if (s_vgot != NPIC || s_agot != NATX)
            printf("FAIL: %d of %d pictures, %d of %d ATRAC3plus frames\n", s_vgot, NPIC, s_agot, NATX);
        CHECK(s_vgot == NPIC && s_agot == NATX);
        CHECK(get_locked(&s_au_found) == NPIC + NATX);
    }
    CHECK(cellDmuxDisableEs(esv) == CELL_OK && cellDmuxDisableEs(esa) == CELL_OK);
    CHECK(cellDmuxClose(h) == CELL_OK);
    printf("PASS %s: %d streams (%u packs), %d pictures, %d ATRAC3plus frames\n", null_mode ? "null" : "pamf",
           streams, s_ps.n / PACK_SIZE, s_vgot, s_agot);
    return 0;
}
