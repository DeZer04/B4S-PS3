/*
 * ps3recomp - cellDmux HLE implementation
 *
 * B4S: a null demuxer with the real ABI. It accepts streams and elementary
 * streams, finds no access units in them, and reports what the library
 * reports around that: DEMUX_DONE for every stream it was handed and
 * FLUSH_DONE for every flushed ES. A movie player driven by it reads its file
 * to the end and finishes without a picture -- which is what Sengoku Basara 4's
 * opening movie needs to hand over to its title screen.
 *
 * The stub this replaces could not be driven at all: it took the CellDmuxCb
 * and CellDmuxEsCb structs as separate register arguments, called the guest
 * callbacks as host function pointers, and returned host pointers from GetAu.
 *
 * Callbacks run on a host worker thread per demuxer, as the library's own
 * PPU thread does, through g_ps3_guest_caller; each message struct is built in
 * the work memory the title handed Open/EnableEs (sized by QueryAttr /
 * QueryEsAttr), so nothing host-side is ever passed to the guest.
 *
 * ponytail: no PES parsing, so no AU_FOUND. A title that needs the pictures or
 * sound of its movies needs a real PAMF demuxer here (2048-byte MPEG-PS packs:
 * video 0xE0+n, private stream 0xBD with the sub id cellPamfStreamTypeToEsFilterId
 * gives).
 */

#include "cellDmux.h"
#include <stdio.h>
#include <stdlib.h>   /* getenv */
#include <string.h>
#include "../../runtime/ppu/ppu_memory.h"   /* vm_read*/vm_write*: guest EA -> host, byte-swapped */
#include "../../runtime/platform/win32_compat.h"   /* SRWLOCK, CONDITION_VARIABLE, CreateThread on POSIX */
#include "ps3emu/guest_call.h"   /* g_ps3_guest_caller -- the callbacks are GUEST OPDs */

/* Handles the guest sees: nonzero, and recognisably ours. */
#define DMUX_HANDLE_BASE  0x0D300000u
#define DMUX_ES_BASE      0x0D3E0000u

/* Work memory the title must provide (QueryAttr / QueryEsAttr). Only the first
 * 0x10 bytes are used, for the message struct handed to the callback. */
#define DMUX_MEM_SIZE     0x10000u
#define DMUX_ES_MEM_SIZE  0x10000u

typedef struct {
    int    in_use;
    u32    streamType;
    u32    cbFunc, cbArg;     /* CellDmuxCb: guest OPD of cbMsgFunc, its argument */
    u32    memAddr;           /* CellDmuxMsg is built at memAddr */
    int    busy;              /* a SetStream whose DEMUX_DONE has not been delivered */
    int    donePending;
    u64    doneUserData;
    u32    flushMask;         /* ES slots with a FLUSH_DONE to deliver */
    int    stop;
    HANDLE thread;
} DmuxSlot;

typedef struct {
    int in_use;
    u32 dmux;                 /* owning DmuxSlot index */
    u32 cbFunc, cbArg;        /* CellDmuxEsCb */
    u32 memAddr;              /* CellDmuxEsMsg is built at memAddr */
    u32 fidMajor, fidSub;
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

/* CellDmuxMsg / CellDmuxEsMsg: { be32 msgType; be64 supplementalInfo @8 }. */
static void write_msg(u32 ea, u32 type, u64 info)
{
    vm_write32(ea + 0, type);
    vm_write32(ea + 4, 0);
    vm_write64(ea + 8, info);
}

static DWORD WINAPI dmux_worker(LPVOID p)
{
    const u32 i = (u32)(uintptr_t)p;
    DmuxSlot* d = &s_dmux[i];
    AcquireSRWLockExclusive(&s_lock);
    while (!d->stop) {
        if (d->donePending) {
            d->donePending = 0;
            const u64 ud = d->doneUserData;
            const u32 fn = d->cbFunc, arg = d->cbArg, msg = d->memAddr;
            ReleaseSRWLockExclusive(&s_lock);
            if (fn && msg && g_ps3_guest_caller) {
                write_msg(msg, CELL_DMUX_MSG_TYPE_DEMUX_DONE, ud);
                g_ps3_guest_caller(fn, DMUX_HANDLE_BASE + i, msg, arg, 0, 0, 0, 0, 0);
            }
            AcquireSRWLockExclusive(&s_lock);
            d->busy = 0;
            WakeAllConditionVariable(&s_cv);
            continue;
        }
        if (d->flushMask) {
            u32 e = 0;
            while (!(d->flushMask & (1u << e))) e++;
            d->flushMask &= ~(1u << e);
            const int live = s_es[e].in_use && s_es[e].dmux == i;
            const u32 fn = s_es[e].cbFunc, arg = s_es[e].cbArg, msg = s_es[e].memAddr;
            ReleaseSRWLockExclusive(&s_lock);
            if (live && fn && msg && g_ps3_guest_caller) {
                write_msg(msg, CELL_DMUX_ES_MSG_TYPE_FLUSH_DONE, 0);
                g_ps3_guest_caller(fn, DMUX_HANDLE_BASE + i, DMUX_ES_BASE + e, msg, arg, 0, 0, 0, 0);
            }
            AcquireSRWLockExclusive(&s_lock);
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
    vm_write32((u32)(uintptr_t)esAttr, DMUX_ES_MEM_SIZE);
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
    if (!memAddr || memSize < 0x10)
        return (s32)CELL_DMUX_ERROR_ARG;

    AcquireSRWLockExclusive(&s_lock);
    int i = 0;
    while (i < CELL_DMUX_MAX_HANDLES && s_dmux[i].in_use) i++;
    if (i == CELL_DMUX_MAX_HANDLES) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_BUSY; }
    DmuxSlot* d = &s_dmux[i];
    memset(d, 0, sizeof *d);
    d->in_use = 1;
    d->streamType = vm_read32((u32)(uintptr_t)type);
    d->cbFunc = vm_read32(cb_ea + 0);
    d->cbArg = vm_read32(cb_ea + 4);
    d->memAddr = memAddr;
    ReleaseSRWLockExclusive(&s_lock);
    d->thread = CreateThread(NULL, 256 * 1024, dmux_worker, (LPVOID)(uintptr_t)i, 0, NULL);

    vm_write32((u32)(uintptr_t)handle, DMUX_HANDLE_BASE + (u32)i);
    printf("[cellDmux] %s(streamType=%u, mem=0x%08X/0x%X, cb=0x%08X) -> handle 0x%08X (null demuxer)\n",
           who, d->streamType, memAddr, memSize, d->cbFunc, DMUX_HANDLE_BASE + (u32)i);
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
        if (s_es[e].in_use && s_es[e].dmux == (u32)i) s_es[e].in_use = 0;
    s_dmux[i].in_use = 0;
    ReleaseSRWLockExclusive(&s_lock);
    printf("[cellDmux] Close(handle=0x%08X)\n", handle);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Data feeding
 * -----------------------------------------------------------------------*/

/* cellDmuxSetStream(handle, streamAddress, streamSize, discontinuity, userData). The stream is "demuxed" at
 * once (nothing found) and handed back with DEMUX_DONE, its userData in supplementalInfo. BUSY while the
 * previous one has not been handed back, as on hardware. */
s32 cellDmuxSetStream(CellDmuxHandle handle, u32 streamAddr, u32 streamSize, b8 discontinuity, u64 userData)
{
    AcquireSRWLockExclusive(&s_lock);
    const int i = dmux_slot(handle);
    if (i < 0) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_ARG; }
    if (s_dmux[i].busy) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_BUSY; }
    s_dmux[i].busy = 1;
    s_dmux[i].donePending = 1;
    s_dmux[i].doneUserData = userData;
    WakeAllConditionVariable(&s_cv);
    ReleaseSRWLockExclusive(&s_lock);
    { static unsigned n; if (n++ < 4 || (n & 1023) == 0)
        printf("[cellDmux] SetStream#%u(handle=0x%08X, addr=0x%X, size=%u, discont=%d)\n",
               n, handle, streamAddr, streamSize, discontinuity); }
    return CELL_OK;
}

/* The current stream (if any) still gets its DEMUX_DONE, which the worker delivers next. */
s32 cellDmuxResetStream(CellDmuxHandle handle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int ok = dmux_slot(handle) >= 0;
    ReleaseSRWLockExclusive(&s_lock);
    return ok ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

s32 cellDmuxResetStreamAndWaitDone(CellDmuxHandle handle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int i = dmux_slot(handle);
    if (i < 0) { ReleaseSRWLockExclusive(&s_lock); return (s32)CELL_DMUX_ERROR_ARG; }
    while (s_dmux[i].in_use && s_dmux[i].busy && !s_dmux[i].stop)
        SleepConditionVariableSRW(&s_cv, &s_lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&s_lock);
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * ES management
 * -----------------------------------------------------------------------*/

/* cellDmuxEnableEs(handle, const CellCodecEsFilterId*, const CellDmuxEsResource*, const CellDmuxEsCb*,
 * const void* esSpecificInfo, CellDmuxEsHandle*). The filter id is four be32 words. */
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
    memset(es, 0, sizeof *es);
    es->in_use = 1;
    es->dmux = (u32)d;
    es->cbFunc = vm_read32(cb + 0);
    es->cbArg = vm_read32(cb + 4);
    es->memAddr = vm_read32(res + 0);
    es->fidMajor = vm_read32(fid + 0);
    es->fidSub = vm_read32(fid + 8);
    ReleaseSRWLockExclusive(&s_lock);

    vm_write32((u32)(uintptr_t)esHandle, DMUX_ES_BASE + (u32)e);
    printf("[cellDmux] EnableEs(handle=0x%08X, filter=%02X/%02X, mem=0x%08X) -> es 0x%08X\n",
           handle, es->fidMajor, es->fidSub, es->memAddr, DMUX_ES_BASE + (u32)e);
    return CELL_OK;
}

s32 cellDmuxDisableEs(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int e = es_slot(esHandle);
    if (e >= 0) {
        s_es[e].in_use = 0;
        s_dmux[s_es[e].dmux].flushMask &= ~(1u << e);
    }
    ReleaseSRWLockExclusive(&s_lock);
    return e >= 0 ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

s32 cellDmuxResetEs(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int ok = es_slot(esHandle) >= 0;
    ReleaseSRWLockExclusive(&s_lock);
    return ok ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

/* FLUSH_DONE once everything before it is out -- here, at once. */
s32 cellDmuxFlushEs(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int e = es_slot(esHandle);
    if (e >= 0) {
        s_dmux[s_es[e].dmux].flushMask |= 1u << e;
        WakeAllConditionVariable(&s_cv);
    }
    ReleaseSRWLockExclusive(&s_lock);
    printf("[cellDmux] FlushEs(es=0x%08X)%s\n", esHandle, e >= 0 ? "" : " -- unknown ES");
    return e >= 0 ? CELL_OK : (s32)CELL_DMUX_ERROR_ARG;
}

/* ---------------------------------------------------------------------------
 * AU retrieval: a null demuxer never has one.
 * -----------------------------------------------------------------------*/

/* cellDmuxGetAu / PeekAu (esHandle, const CellDmuxAuInfo** auInfo, void** auSpecificInfo) and the Ex forms. */
s32 cellDmuxGetAu(CellDmuxEsHandle esHandle, void* auInfo, void* auSpecificInfo)
{
    (void)auInfo; (void)auSpecificInfo;
    AcquireSRWLockExclusive(&s_lock);
    const int ok = es_slot(esHandle) >= 0;
    ReleaseSRWLockExclusive(&s_lock);
    return ok ? (s32)CELL_DMUX_ERROR_EMPTY : (s32)CELL_DMUX_ERROR_ARG;
}

s32 cellDmuxPeekAu(CellDmuxEsHandle esHandle, void* auInfo, void* auSpecificInfo)
{
    return cellDmuxGetAu(esHandle, auInfo, auSpecificInfo);
}

s32 cellDmuxGetAuEx(CellDmuxEsHandle esHandle, void* auInfoEx, void* auSpecificInfo)
{
    return cellDmuxGetAu(esHandle, auInfoEx, auSpecificInfo);
}

s32 cellDmuxPeekAuEx(CellDmuxEsHandle esHandle, void* auInfoEx, void* auSpecificInfo)
{
    return cellDmuxGetAu(esHandle, auInfoEx, auSpecificInfo);
}

/* Nothing was handed out, so there is nothing to release. */
s32 cellDmuxReleaseAu(CellDmuxEsHandle esHandle)
{
    AcquireSRWLockExclusive(&s_lock);
    const int ok = es_slot(esHandle) >= 0;
    ReleaseSRWLockExclusive(&s_lock);
    return ok ? (s32)CELL_DMUX_ERROR_SEQ : (s32)CELL_DMUX_ERROR_ARG;
}
