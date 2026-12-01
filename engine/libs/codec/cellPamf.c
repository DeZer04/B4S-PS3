/*
 * ps3recomp - cellPamf HLE implementation
 *
 * Parses PAMF container headers to extract stream information.
 * The actual PAMF header format is parsed to provide correct stream
 * counts and codec parameters to cellDmux/cellVdec/cellAdec.
 */

#include "cellPamf.h"
#include "../../runtime/ppu/ppu_memory.h"   /* GUEST_PTR, vm_write*: guest EA -> host pointer */
#include <stdio.h>
#include <stdlib.h>   /* getenv */
#include <string.h>

/* ---------------------------------------------------------------------------
 * PAMF file header layout (big-endian on disc)
 *
 * B4S: this replaces a made-up layout (byte offsets at 0x08, a stream count at
 * 0x14, 24-byte descriptors with stream types 1..6). Real PAMF files -- checked
 * against Sengoku Basara 4's movie/op_01.pam -- read as follows, and with the
 * old layout every movie came back as "0 streams, dataOffset=0x1" and the
 * title's movie threads gave up.
 *
 * Offset  Size  Description
 * 0x00    4     Magic "PAMF"
 * 0x04    4     Version, ASCII ("0040" / "0041")
 * 0x08    4     Data offset, in 2048-byte units (the header size)
 * 0x0C    4     Data size, in 2048-byte units
 * 0x50    4     Table size
 * 0x56    2+4   Presentation start time, 33-bit PTS (high 16 / low 32)
 * 0x5C    2+4   Presentation end time
 * 0x62    4     Mux rate bound (max)
 * 0x66    4     Mux rate (min)
 * 0x6D    1     Number of streams
 * 0x88    0x30  Stream headers, one per stream:
 *                 +0x00 stream (codec) type: 0x1B AVC, 0x02 M2V, 0xDC ATRAC3plus,
 *                       0x80 LPCM, 0x81 AC3, 0xDD user data
 *                 +0x04 PES stream id major (0xE0+n video, 0xBD private)
 *                 +0x05 PES stream id minor
 *                 +0x08 EP table offset (from the file start), +0x0C EP count
 *                 +0x10 codec-specific information (0x20 bytes)
 * EP entries are 12 bytes: be16 index/reference-picture word, be16 PTS high,
 * be32 PTS low, be32 offset in 2048-byte units from the start of the data.
 *
 * We access these via raw byte offsets rather than a packed struct to
 * avoid alignment/padding issues across compilers.
 * -----------------------------------------------------------------------*/

#define PAMF_OFF_MAGIC            0x00
#define PAMF_OFF_VERSION          0x04
#define PAMF_OFF_DATA_OFFSET      0x08
#define PAMF_OFF_DATA_SIZE        0x0C
#define PAMF_OFF_START_PTS        0x56
#define PAMF_OFF_END_PTS          0x5C
#define PAMF_OFF_MUX_RATE_MAX     0x62
#define PAMF_OFF_NUM_STREAMS      0x6D
#define PAMF_OFF_STREAM_TABLE     0x88

/* Size the header must have to hold the stream table's start */
#define PAMF_MIN_HEADER_SIZE      PAMF_OFF_STREAM_TABLE

/* Stream header size (0x30 bytes per stream) */
#define PAMF_STREAM_DESC_SIZE     0x30
#define PAMF_EP_ENTRY_SIZE        12

/* Stream (codec) type values in the PAMF file (different from SDK constants!) */
#define PAMF_RAW_TYPE_AVC         0x1B
#define PAMF_RAW_TYPE_M2V         0x02
#define PAMF_RAW_TYPE_ATRAC3PLUS  0xDC
#define PAMF_RAW_TYPE_LPCM        0x80
#define PAMF_RAW_TYPE_AC3         0x81
#define PAMF_RAW_TYPE_USERDATA    0xDD

/* ---------------------------------------------------------------------------
 * Endian helpers (PAMF is big-endian)
 * -----------------------------------------------------------------------*/
static u32 be32(const void* p)
{
    const u8* b = (const u8*)p;
    return ((u32)b[0] << 24) | ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3];
}

static u16 be16(const void* p)
{
    const u8* b = (const u8*)p;
    return ((u16)b[0] << 8) | b[1];
}

/* 33-bit PTS stored as be16 high + be32 low, returned as CellCodecTimeStamp (upper, lower) packed in a u64. */
static u64 pamf_pts(const u8* p)
{
    return ((u64)be16(p) << 32) | be32(p + 2);
}

/* ---------------------------------------------------------------------------
 * Raw-type to SDK-type conversion
 * -----------------------------------------------------------------------*/
static s32 raw_type_to_sdk(u8 rawType)
{
    switch (rawType) {
    case PAMF_RAW_TYPE_AVC:        return CELL_PAMF_STREAM_TYPE_AVC;
    case PAMF_RAW_TYPE_M2V:        return CELL_PAMF_STREAM_TYPE_M2V;
    case PAMF_RAW_TYPE_ATRAC3PLUS: return CELL_PAMF_STREAM_TYPE_ATRAC3PLUS;
    case PAMF_RAW_TYPE_AC3:        return CELL_PAMF_STREAM_TYPE_AC3;
    case PAMF_RAW_TYPE_LPCM:       return CELL_PAMF_STREAM_TYPE_PAMF_LPCM;
    case PAMF_RAW_TYPE_USERDATA:   return CELL_PAMF_STREAM_TYPE_USER_DATA;
    default:                       return -1;
    }
}

/* ---------------------------------------------------------------------------
 * Reader state lives HOST-side, keyed by the guest EA.
 *
 * The title allocates a CellPamfReader and passes its address in. Our
 * CellPamfReader is a HOST-layout struct -- an 8-byte void* first member, 32
 * bytes total -- while the guest's is 28 bytes with a 4-byte pointer. So we
 * cannot simply translate the pointer and write through it: that stores four
 * bytes past the end of the caller's struct, and the pamfAddr field would hold
 * a 64-bit host pointer the guest could never use. Key off the EA instead and
 * never write the guest's copy; the title treats the reader as opaque.
 *
 * ponytail: linear scan over 8 slots. A title juggling more PAMF readers than
 * that wants a hash; nothing has needed even two.
 * -----------------------------------------------------------------------*/
#define PAMF_MAX_READERS 8
static struct { u32 ea; int in_use; CellPamfReader r; } s_readers[PAMF_MAX_READERS];

static CellPamfReader* pamf_host(CellPamfReader* guest_ea)
{
    u32 ea = (u32)(uintptr_t)guest_ea;
    if (!ea)
        return NULL;
    for (int i = 0; i < PAMF_MAX_READERS; i++)
        if (s_readers[i].in_use && s_readers[i].ea == ea)
            return &s_readers[i].r;
    for (int i = 0; i < PAMF_MAX_READERS; i++)
        if (!s_readers[i].in_use) {
            s_readers[i].in_use = 1;
            s_readers[i].ea = ea;
            memset(&s_readers[i].r, 0, sizeof(s_readers[i].r));
            return &s_readers[i].r;
        }
    return NULL;
}

/* The reader a successful cellPamfReaderInitialize set up at this EA, or NULL.
 * Every call except Initialize goes through this. pamf_host hands out a fresh,
 * zeroed slot for an EA it hasn't seen, which only Initialize should do: a
 * getter called on a reader the title never initialised (its movie never
 * opened, say) got a slot with pamfAddr NULL and read the header through it.
 * An Initialize that failed leaves its slot with pamfAddr NULL, so that reader
 * stays invalid too. */
static CellPamfReader* pamf_get(CellPamfReader* guest_ea)
{
    u32 ea = (u32)(uintptr_t)guest_ea;
    if (!ea)
        return NULL;
    for (int i = 0; i < PAMF_MAX_READERS; i++)
        if (s_readers[i].in_use && s_readers[i].ea == ea)
            return s_readers[i].r.pamfAddr ? &s_readers[i].r : NULL;
    return NULL;
}

/* B4S: a guest PAMF header, checked: magic, and the 0x88 bytes before the stream table. NULL if not one. */
static const u8* pamf_header(u32 ea)
{
    if (!ea)
        return NULL;
    const u8* base = GUEST_PTR((void*)(uintptr_t)ea, const u8*);
    return be32(base + PAMF_OFF_MAGIC) == CELL_PAMF_MAGIC ? base : NULL;
}

/* ---------------------------------------------------------------------------
 * Header queries without a reader
 * -----------------------------------------------------------------------*/

/* B4S: cellPamfGetHeaderSize(pAddr, fileSize, u64* pSize) and ...2(pAddr, fileSize, attribute, pSize): the
 * header ends where the data starts, at the data offset (2048-byte units). Faked as unregistered imports they
 * returned OK with *pSize untouched, and the title read the header back short. */
s32 cellPamfGetHeaderSize(void* pAddr, u64 fileSize, u64* pSize)
{
    (void)fileSize;
    const u8* base = pamf_header((u32)(uintptr_t)pAddr);
    if (!base || !pSize)
        return (s32)(base ? CELL_PAMF_ERROR_INVALID_ARG : CELL_PAMF_ERROR_INVALID_HEADER);
    vm_write64((u32)(uintptr_t)pSize, (u64)be32(base + PAMF_OFF_DATA_OFFSET) << 11);
    return CELL_OK;
}

s32 cellPamfGetHeaderSize2(void* pAddr, u64 fileSize, u32 attribute, u64* pSize)
{
    (void)attribute;
    return cellPamfGetHeaderSize(pAddr, fileSize, pSize);
}

/* B4S: cellPamfGetStreamOffsetAndSize(pAddr, fileSize, u64* pOffset, u64* pSize): where the multiplexed data
 * starts and how long it is, both in bytes. op_01.pam: offset 0x800, size 0x1F565 * 2048 = the file less its
 * header. */
s32 cellPamfGetStreamOffsetAndSize(void* pAddr, u64 fileSize, u64* pOffset, u64* pSize)
{
    (void)fileSize;
    const u8* base = pamf_header((u32)(uintptr_t)pAddr);
    if (!base)
        return (s32)CELL_PAMF_ERROR_INVALID_HEADER;
    if (!pOffset || !pSize)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    vm_write64((u32)(uintptr_t)pOffset, (u64)be32(base + PAMF_OFF_DATA_OFFSET) << 11);
    vm_write64((u32)(uintptr_t)pSize, (u64)be32(base + PAMF_OFF_DATA_SIZE) << 11);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Reader lifecycle
 * -----------------------------------------------------------------------*/

s32 cellPamfReaderInitialize(CellPamfReader* reader, void* pamfAddr,
                              u32 pamfSize, u32 attribute)
{
    reader = pamf_host(reader);
    (void)attribute;

    printf("[cellPamf] ReaderInitialize(addr=%p, size=%u)\n", pamfAddr, pamfSize);

    /* A size of 0 means the caller does not know it; anything else must hold the header. */
    if (!reader || !pamfAddr || (pamfSize && pamfSize < PAMF_MIN_HEADER_SIZE))
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    const u8* base = pamf_header((u32)(uintptr_t)pamfAddr);
    if (!base) {
        printf("[cellPamf] Invalid PAMF magic\n");
        return (s32)CELL_PAMF_ERROR_INVALID_HEADER;
    }

    reader->pamfAddr = (void*)base;
    reader->pamfSize = pamfSize;
    reader->dataOffset = be32(base + PAMF_OFF_DATA_OFFSET) << 11;
    reader->dataSize = be32(base + PAMF_OFF_DATA_SIZE) << 11;
    reader->streamTableOffset = PAMF_OFF_STREAM_TABLE;
    reader->numStreams = base[PAMF_OFF_NUM_STREAMS];
    reader->currentStream = 0;
    reader->currentEP = 0;

    printf("[cellPamf] PAMF %.4s: %u streams, dataOffset=0x%X, dataSize=%u, muxRate=%u\n",
           (const char*)(base + PAMF_OFF_VERSION),
           reader->numStreams, reader->dataOffset, reader->dataSize,
           be32(base + PAMF_OFF_MUX_RATE_MAX));

    /* Log each stream header */
    for (u32 i = 0; i < reader->numStreams; i++) {
        const u8* desc = base + reader->streamTableOffset + i * PAMF_STREAM_DESC_SIZE;
        printf("[cellPamf]   stream[%u]: type=0x%02X (sdk=%d) id=%02X/%02X eps=%u\n",
               i, desc[0], raw_type_to_sdk(desc[0]), desc[4], desc[5], be32(desc + 0x0C));
    }

    return CELL_OK;
}

s32 cellPamfReaderGetPresentationStartTime(CellPamfReader* reader, u64* startTime)
{
    reader = pamf_get(reader);
    if (!reader || !startTime)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    const u8* base = (const u8*)reader->pamfAddr;
    vm_write64((u32)(uintptr_t)startTime, pamf_pts(base + PAMF_OFF_START_PTS));
    return CELL_OK;
}

s32 cellPamfReaderGetPresentationEndTime(CellPamfReader* reader, u64* endTime)
{
    reader = pamf_get(reader);
    if (!reader || !endTime)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    const u8* base = (const u8*)reader->pamfAddr;
    vm_write64((u32)(uintptr_t)endTime, pamf_pts(base + PAMF_OFF_END_PTS));
    return CELL_OK;
}

u32 cellPamfReaderGetMuxRateBound(CellPamfReader* reader)
{
    reader = pamf_get(reader);
    if (!reader)
        return 0;

    const u8* base = (const u8*)reader->pamfAddr;
    return be32(base + PAMF_OFF_MUX_RATE_MAX);
}

/* ---------------------------------------------------------------------------
 * Stream queries
 * -----------------------------------------------------------------------*/

s32 cellPamfReaderGetNumberOfStreams(CellPamfReader* reader)
{
    reader = pamf_get(reader);
    if (!reader)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    return reader->numStreams;
}

/* Get pointer to raw stream descriptor bytes by absolute index */
static const u8* get_stream_desc_raw(CellPamfReader* reader, u32 index)
{
    if (!reader || index >= reader->numStreams)
        return NULL;

    const u8* base = (const u8*)reader->pamfAddr;
    return base + reader->streamTableOffset + index * PAMF_STREAM_DESC_SIZE;
}

/* Get SDK stream type for a given absolute stream index */
static s32 get_stream_sdk_type(CellPamfReader* reader, u32 index)
{
    const u8* desc = get_stream_desc_raw(reader, index);
    if (!desc) return -1;
    return raw_type_to_sdk(desc[0]);
}

/* B4S: the channel of a stream within its type, from its PES stream id: 0xE0+n for video, the private-stream
 * sub id's low nibble (minor id) for the rest. */
static u8 get_stream_channel(const u8* desc)
{
    const s32 t = raw_type_to_sdk(desc[0]);
    return (u8)((t == CELL_PAMF_STREAM_TYPE_AVC || t == CELL_PAMF_STREAM_TYPE_M2V) ? desc[4] & 0x0F : desc[5] & 0x0F);
}

s32 cellPamfReaderGetNumberOfSpecificStreams(CellPamfReader* reader, u8 streamType)
{
    reader = pamf_get(reader);
    if (!reader)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    s32 count = 0;
    for (u32 i = 0; i < reader->numStreams; i++) {
        if (get_stream_sdk_type(reader, i) == (s32)streamType)
            count++;
    }
    return count;
}

s32 cellPamfReaderSetStreamWithType(CellPamfReader* reader, u8 streamType, u32 streamIndex)
{
    reader = pamf_get(reader);
    if (!reader)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    u32 found = 0;
    for (u32 i = 0; i < reader->numStreams; i++) {
        if (get_stream_sdk_type(reader, i) == (s32)streamType) {
            if (found == streamIndex) {
                reader->currentStream = (u8)i;
                return CELL_OK;
            }
            found++;
        }
    }
    return (s32)CELL_PAMF_ERROR_STREAM_NOT_FOUND;
}

s32 cellPamfReaderSetStreamWithTypeAndChannel(CellPamfReader* reader, u8 streamType, u32 channel)
{
    /* Forward the GUEST pointer untouched: cellPamfReaderSetStreamWithType
     * resolves it itself, and pamf_get keys on the guest EA -- handing it an
     * already-resolved host pointer would key a second, empty slot. */
    return cellPamfReaderSetStreamWithType(reader, streamType, channel);
}

s32 cellPamfReaderSetStreamWithIndex(CellPamfReader* reader, u32 streamIndex)
{
    reader = pamf_get(reader);
    if (!reader)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    if (streamIndex >= reader->numStreams)
        return (s32)CELL_PAMF_ERROR_STREAM_NOT_FOUND;

    reader->currentStream = (u8)streamIndex;
    return CELL_OK;
}

/* B4S: cellPamfReaderGetStreamTypeAndChannel(reader, u8* pType, u8* pCh): the current stream's SDK type and its
 * channel. Unregistered, it left both untouched. */
s32 cellPamfReaderGetStreamTypeAndChannel(CellPamfReader* reader, u8* pType, u8* pCh)
{
    reader = pamf_get(reader);
    if (!reader || !pType)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    const u8* desc = get_stream_desc_raw(reader, reader->currentStream);
    if (!desc)
        return (s32)CELL_PAMF_ERROR_STREAM_NOT_FOUND;
    vm_write8((u32)(uintptr_t)pType, (u8)raw_type_to_sdk(desc[0]));
    if (pCh)
        vm_write8((u32)(uintptr_t)pCh, get_stream_channel(desc));
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Stream info extraction -- reads codec parameters from the stream header's
 * codec-specific bytes (+0x10..+0x2F). Written to the guest big-endian at the
 * SDK struct offsets.
 *
 *   M2V: +0x10 profile_and_level_indication; +0x12 bit 7 progressive_sequence,
 *        bit 6 video_signal_info_flag, low nibble frame_rate_code; +0x13
 *        aspect_ratio_information; +0x18/+0x1A width/height in 16-pixel units;
 *        +0x1C/+0x1E horizontal/vertical size values (pixels); +0x24..+0x28
 *        video_format, full-range flag, colour primaries, transfer, matrix.
 *        (op_01.pam: 44 00 C4 01 .. 0050 002D 0500 02D0 .. A0 01 01 01 =
 *        main@high, progressive, 29.97 Hz, square, 1280x720.)
 *   AVC: same size fields; profile_idc +0x10, level_idc +0x11.
 *   ATRAC3plus / AC3 / LPCM: +0x12 channel count, +0x13 sampling frequency
 *        code (1 = 48 kHz), LPCM +0x14 bits per sample code (1 = 16, 3 = 24).
 * ponytail: AVC and LPCM have no title here to check the bytes against.
 * -----------------------------------------------------------------------*/
static u32 audio_sample_rate(u8 code)
{
    return code == 2 ? 44100u : 48000u;
}

s32 cellPamfReaderGetStreamInfo(CellPamfReader* reader, void* info, u32 infoSize)
{
    reader = pamf_get(reader);
    if (!reader || !info)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    const u32 ea = (u32)(uintptr_t)info;
    const u8* desc = get_stream_desc_raw(reader, reader->currentStream);
    if (!desc)
        return (s32)CELL_PAMF_ERROR_STREAM_NOT_FOUND;
    const u8* c = desc + 0x10;

    switch (raw_type_to_sdk(desc[0])) {
    case CELL_PAMF_STREAM_TYPE_M2V:
        /* CellPamfM2vInfo (0x18): profileAndLevelIndication, progressiveSequence, videoSignalInfoFlag,
         * frameRateInfo, aspectRatioIdc @0-4; be16 sarWidth/sarHeight @6/8; horizontalSize/verticalSize @0xA/0xC;
         * horizontalSizeValue/verticalSizeValue @0xE/0x10; videoFormat, videoFullRangeFlag, colourPrimaries,
         * transferCharacteristics, matrixCoefficients @0x12-0x16. */
        if (infoSize < 0x18)
            return (s32)CELL_PAMF_ERROR_INVALID_ARG;
        for (u32 o = 0; o < 0x18; o++) vm_write8(ea + o, 0);
        vm_write8(ea + 0x00, c[0x00]);
        vm_write8(ea + 0x01, (u8)(c[0x02] >> 7));
        vm_write8(ea + 0x02, (u8)((c[0x02] >> 6) & 1));
        vm_write8(ea + 0x03, (u8)(c[0x02] & 0x0F));
        vm_write8(ea + 0x04, c[0x03]);
        vm_write16(ea + 0x06, 1);
        vm_write16(ea + 0x08, 1);
        vm_write16(ea + 0x0A, (u16)(be16(c + 0x08) * 16));
        vm_write16(ea + 0x0C, (u16)(be16(c + 0x0A) * 16));
        vm_write16(ea + 0x0E, be16(c + 0x0C));
        vm_write16(ea + 0x10, be16(c + 0x0E));
        for (u32 o = 0; o < 5; o++) vm_write8(ea + 0x12 + o, c[0x14 + o]);
        printf("[cellPamf] M2V info: pl=0x%02X %ux%u frameRate=%u aspect=%u\n",
               c[0], be16(c + 0x0C), be16(c + 0x0E), c[2] & 0x0F, c[3]);
        break;

    case CELL_PAMF_STREAM_TYPE_AVC:
        /* CellPamfAvcInfo: profileIdc, levelIdc @0/1, ...; be16 horizontalSize/verticalSize @0xA/0xC as in M2V. */
        if (infoSize < 0x18)
            return (s32)CELL_PAMF_ERROR_INVALID_ARG;
        for (u32 o = 0; o < 0x18; o++) vm_write8(ea + o, 0);
        vm_write8(ea + 0x00, c[0x00]);
        vm_write8(ea + 0x01, c[0x01]);
        vm_write16(ea + 0x0A, be16(c + 0x0C));
        vm_write16(ea + 0x0C, be16(c + 0x0E));
        printf("[cellPamf] AVC info: profile=%u level=%u %ux%u\n", c[0], c[1], be16(c + 0x0C), be16(c + 0x0E));
        break;

    case CELL_PAMF_STREAM_TYPE_ATRAC3PLUS:
    case CELL_PAMF_STREAM_TYPE_AC3:
    case CELL_PAMF_STREAM_TYPE_PAMF_LPCM: {
        /* CellPamfAtrac3plusInfo / CellPamfAc3Info: be32 samplingFrequency, u8 numberOfChannels (8 bytes);
         * CellPamfLpcmInfo adds be16 bitsPerSample @6.
         * B4S: samplingFrequency and bitsPerSample are the SDK's CODES (CELL_PAMF_FS_48kHz = 1,
         * CELL_PAMF_BIT_LENGTH_16 = 1 / _24 = 3), the header's own nibbles, not Hz and bits. Sengoku Basara 4's
         * movie player compares samplingFrequency with 1 and only then takes its rate (48000), sample size
         * and channel count; with 48000 here it kept all three 0, sized its PCM ring 0 * 0 * 4 bytes and
         * every cellAdecGetPcm wrote 16 KB over the allocator objects that followed the tiny block. */
        if (infoSize < 8)
            return (s32)CELL_PAMF_ERROR_INVALID_ARG;
        const u32 fs = c[0x03] & 0x0Fu;
        u8 ch = c[0x02] ? c[0x02] : 2;
        { const char* e = getenv("PS3_PAMF_MAX_CH");   /* MOVIE-DEBUG: report fewer channels */
          if (e && *e && ch > (u8)atoi(e)) ch = (u8)atoi(e); }
        vm_write32(ea + 0, fs);
        vm_write32(ea + 4, 0);
        vm_write8(ea + 4, ch);
        if (raw_type_to_sdk(desc[0]) == CELL_PAMF_STREAM_TYPE_PAMF_LPCM)
            vm_write16(ea + 6, (u16)(c[0x04] == 3 ? 3 : 1));
        printf("[cellPamf] audio info: type 0x%02X, %u ch, %u Hz (code %u)\n", desc[0], ch,
               audio_sample_rate(c[0x03]), fs);
        break;
    }

    default:
        return (s32)CELL_PAMF_ERROR_NOT_AVAILABLE;
    }

    return CELL_OK;
}

s32 cellPamfReaderGetStreamIndex(CellPamfReader* reader)
{
    reader = pamf_get(reader);
    if (!reader)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    return reader->currentStream;
}

/* B4S: cellPamfStreamTypeToEsFilterId(type, ch, CellCodecEsFilterId*): the PES stream id a stream of this type
 * and channel is multiplexed under, as four be32 words (filterIdMajor, filterIdMinor, supplementalInfo1,
 * supplementalInfo2), laid out as the SDK's library fills them (per RPCS3's notes): video is major 0xE0+ch,
 * with supplementalInfo1 = 1 for AVC; the rest are private stream 1 (major 0xBD) told apart by the sub stream
 * id in filterIdMinor: ATRAC3plus 0x00+ch, user data 0x20+ch, AC3 0x30+ch, LPCM 0x40+ch. cellDmux's EnableEs
 * matches on these. (An earlier version put the sub id in supplementalInfo1; nothing read it then.) */
s32 cellPamfStreamTypeToEsFilterId(u8 streamType, u8 streamIndex,
                                     void* esFilterId)
{
    if (!esFilterId || streamIndex >= 16)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    u32 major = 0xBD, minor = 0, sup1 = 0;
    switch (streamType) {
    case CELL_PAMF_STREAM_TYPE_AVC:        major = 0xE0u + streamIndex; sup1 = 1; break;
    case CELL_PAMF_STREAM_TYPE_M2V:        major = 0xE0u + streamIndex; break;
    case CELL_PAMF_STREAM_TYPE_ATRAC3PLUS: minor = 0x00u + streamIndex; break;
    case CELL_PAMF_STREAM_TYPE_USER_DATA:  minor = 0x20u + streamIndex; break;
    case CELL_PAMF_STREAM_TYPE_AC3:        minor = 0x30u + streamIndex; break;
    case CELL_PAMF_STREAM_TYPE_PAMF_LPCM:  minor = 0x40u + streamIndex; break;
    default: return (s32)CELL_PAMF_ERROR_INVALID_ARG;
    }
    const u32 ea = (u32)(uintptr_t)esFilterId;
    vm_write32(ea + 0x0, major);
    vm_write32(ea + 0x4, minor);
    vm_write32(ea + 0x8, sup1);
    vm_write32(ea + 0xC, 0);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Entry point navigation (per stream; video streams carry the EP table)
 * -----------------------------------------------------------------------*/

s32 cellPamfReaderGetNumberOfEp(CellPamfReader* reader, s32* numEp)
{
    reader = pamf_get(reader);
    if (!reader || !numEp)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    const u8* desc = get_stream_desc_raw(reader, reader->currentStream);
    vm_write32((u32)(uintptr_t)numEp, desc ? be32(desc + 0x0C) : 0);
    return CELL_OK;
}

/* CellPamfEp: be32 indexN, be32 nThRefPictureOffset, CellCodecTimeStamp pts (be32 upper, lower), be64 rpnOffset. */
s32 cellPamfReaderGetEp(CellPamfReader* reader, u32 epIndex, CellPamfEp* ep)
{
    reader = pamf_get(reader);
    if (!reader || !ep)
        return (s32)CELL_PAMF_ERROR_INVALID_ARG;

    const u8* base = (const u8*)reader->pamfAddr;
    const u8* desc = get_stream_desc_raw(reader, reader->currentStream);
    if (!desc || epIndex >= be32(desc + 0x0C))
        return (s32)CELL_PAMF_ERROR_EP_NOT_FOUND;

    const u8* e = base + be32(desc + 0x08) + epIndex * PAMF_EP_ENTRY_SIZE;
    const u16 v0 = be16(e);
    const u32 ea = (u32)(uintptr_t)ep;
    vm_write32(ea + 0x00, (u32)(v0 >> 14) + 1);
    vm_write32(ea + 0x04, ((u32)(v0 & 0x1FFF) << 11) + 0x800);
    vm_write32(ea + 0x08, be16(e + 2));
    vm_write32(ea + 0x0C, be32(e + 4));
    vm_write64(ea + 0x10, (u64)be32(e + 8) << 11);
    return CELL_OK;
}
