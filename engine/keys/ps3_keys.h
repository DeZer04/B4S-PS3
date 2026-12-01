/* ps3_keys.h -- the PS3 platform keys the EDAT/SDAT code needs, from a local file.
 *
 * No key is in this repository. They are read at build time from
 * ps3_keys.local.h next to this file, which git ignores and which you make
 * yourself from ps3_keys.template.h (names, format and what each key is for).
 * Without it everything still builds: EDAT/SDAT decryption is then off, the
 * runtime says so once in the log and opens such files as they are.
 *
 * For every key NAME this header provides
 *   PS3_KEY_NAME       a 16-byte brace initializer (all zero when unset)
 *   PS3_KEY_HAVE_NAME  1 when ps3_keys.local.h defines it, else 0
 * and the groups the code checks before it decrypts anything:
 *   PS3_KEYS_HAVE_EDAT   edat.c: SDAT_KEY, EDAT_KEY_0, EDAT_KEY_1, NP_OMAC_KEY_2
 *   PS3_KEYS_HAVE_SDATA  sdata_decrypt.h: SDAT_KEY, EDAT_KEY_0
 * The Python tools read the same keys through engine/tools/ps3_keys.py.
 */
#ifndef PS3_KEYS_H
#define PS3_KEYS_H

#if defined(__has_include)
#  if __has_include("ps3_keys.local.h")
#    include "ps3_keys.local.h"
#  endif
#endif

#ifdef PS3_KEY_SDAT_KEY
#  define PS3_KEY_HAVE_SDAT_KEY 1
#else
#  define PS3_KEY_HAVE_SDAT_KEY 0
#  define PS3_KEY_SDAT_KEY { 0 }
#endif
#ifdef PS3_KEY_EDAT_KEY_0
#  define PS3_KEY_HAVE_EDAT_KEY_0 1
#else
#  define PS3_KEY_HAVE_EDAT_KEY_0 0
#  define PS3_KEY_EDAT_KEY_0 { 0 }
#endif
#ifdef PS3_KEY_EDAT_KEY_1
#  define PS3_KEY_HAVE_EDAT_KEY_1 1
#else
#  define PS3_KEY_HAVE_EDAT_KEY_1 0
#  define PS3_KEY_EDAT_KEY_1 { 0 }
#endif
#ifdef PS3_KEY_NP_OMAC_KEY_2
#  define PS3_KEY_HAVE_NP_OMAC_KEY_2 1
#else
#  define PS3_KEY_HAVE_NP_OMAC_KEY_2 0
#  define PS3_KEY_NP_OMAC_KEY_2 { 0 }
#endif
#ifdef PS3_KEY_NP_KLIC_FREE
#  define PS3_KEY_HAVE_NP_KLIC_FREE 1
#else
#  define PS3_KEY_HAVE_NP_KLIC_FREE 0
#  define PS3_KEY_NP_KLIC_FREE { 0 }
#endif
#ifdef PS3_KEY_NP_PSX_KEY
#  define PS3_KEY_HAVE_NP_PSX_KEY 1
#else
#  define PS3_KEY_HAVE_NP_PSX_KEY 0
#  define PS3_KEY_NP_PSX_KEY { 0 }
#endif
#ifdef PS3_KEY_NP_PSP_KEY_1
#  define PS3_KEY_HAVE_NP_PSP_KEY_1 1
#else
#  define PS3_KEY_HAVE_NP_PSP_KEY_1 0
#  define PS3_KEY_NP_PSP_KEY_1 { 0 }
#endif
#ifdef PS3_KEY_NP_PSP_KEY_2
#  define PS3_KEY_HAVE_NP_PSP_KEY_2 1
#else
#  define PS3_KEY_HAVE_NP_PSP_KEY_2 0
#  define PS3_KEY_NP_PSP_KEY_2 { 0 }
#endif

#define PS3_KEYS_HAVE_EDAT  (PS3_KEY_HAVE_SDAT_KEY && PS3_KEY_HAVE_EDAT_KEY_0 && \
                             PS3_KEY_HAVE_EDAT_KEY_1 && PS3_KEY_HAVE_NP_OMAC_KEY_2)
#define PS3_KEYS_HAVE_SDATA (PS3_KEY_HAVE_SDAT_KEY && PS3_KEY_HAVE_EDAT_KEY_0)

#define PS3_KEYS_HELP "no PS3 keys: engine/keys/ps3_keys.local.h is missing or incomplete " \
                      "(copy engine/keys/ps3_keys.template.h and fill it in; README.md, \"Keys\")"

#endif /* PS3_KEYS_H */
