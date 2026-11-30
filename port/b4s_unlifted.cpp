/*
 * B4S: call targets the lift references but never emitted.
 *
 * All ten are named by func_01226CB8, a pointer table in the read-only data the
 * lifter read as code (its body is nothing but .word lines), so no real guest
 * path should reach them. Each traps with its address instead of failing the link.
 */
#include <cstdio>
#include <cstdlib>
#include "ppu_context.h"

static void b4s_unlifted(unsigned addr, ppu_context* ctx)
{
    std::fprintf(stderr, "[b4s] unlifted guest function 0x%08X called (lr=0x%08llX)\n", addr,
                 (unsigned long long)ctx->lr);
    std::abort();
}

#define UNLIFTED(a) void func_##a(ppu_context* ctx) { b4s_unlifted(0x##a##u, ctx); }
UNLIFTED(0122E9AC)
UNLIFTED(0122EF84)
UNLIFTED(01232550)
UNLIFTED(0123259C)
UNLIFTED(012325E8)
UNLIFTED(01232634)
UNLIFTED(01232680)
UNLIFTED(012326CC)
UNLIFTED(01232718)
UNLIFTED(012336D0)
