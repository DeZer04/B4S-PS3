/* ps3_keys.template.h -- the format of ps3_keys.local.h. It holds no key values.
 *
 * Copy this file to ps3_keys.local.h in this directory (git ignores *.local.*), uncomment the keys you
 * have and put each key's 16 bytes in its braces:
 *
 *     #define PS3_KEY_SDAT_KEY       { 0x.., 0x.., ... }      (16 values, 0x00-0xFF)
 *
 * A key left commented out is unset. These are the PS3 platform constants that other PS3 tools also
 * use; this repository does not ship them, bring them from your own source.
 *
 *   C       engine/keys/ps3_keys.h includes ps3_keys.local.h when it exists (__has_include).
 *   Python  engine/tools/ps3_keys.py reads ps3_keys.local.json (format: ps3_keys.template.json), or
 *           this header's PS3_KEY_* lines when there is no JSON, or the file named by $PS3_KEYS_FILE.
 *
 * Name            Used by                                         What it is
 * SDAT_KEY        edat.c, sdata_decrypt.h, extract_jobmods.py     SDAT (NPD with the SDAT flag): file key = dev_hash ^ SDAT_KEY
 * EDAT_KEY_0      edat.c, sdata_decrypt.h, extract_jobmods.py     unwraps the block keys (EDAT_ENCRYPTED_KEY flag), NPD version < 4
 * EDAT_KEY_1      edat.c                                          the same for NPD version 4
 * NP_OMAC_KEY_2   edat.c                                          dev_hash = AES-CMAC(klicensee ^ NP_OMAC_KEY_2) over the NPD header
 * NP_KLIC_FREE    edat.c, optional                                built-in klicensee: free content
 * NP_PSX_KEY      edat.c, optional                                built-in klicensee: PSOne Classics
 * NP_PSP_KEY_1    edat.c, optional                                built-in klicensee: PSP minis
 * NP_PSP_KEY_2    edat.c, optional                                built-in klicensee: PSP remasters
 * PS3_GPKG_KEY    pkg_extract.py, optional                        AES-CTR key of retail (finalized) .pkg files
 * PSP_PKG_KEY     pkg_extract.py, optional                        AES-CTR key of PSP / PS1 Classic .pkg files
 *
 * Without the first four the runtime does not decrypt EDAT/SDAT files: it logs that once and opens them
 * as they are (the game then cannot read its DLC .edat files). Nothing crashes. A title's own
 * klicensee is not needed here: the game passes it in at run time (sceNpDrmIsAvailable).
 */
#ifndef PS3_KEYS_LOCAL_H
#define PS3_KEYS_LOCAL_H

/* #define PS3_KEY_SDAT_KEY       { 16 bytes } */
/* #define PS3_KEY_EDAT_KEY_0     { 16 bytes } */
/* #define PS3_KEY_EDAT_KEY_1     { 16 bytes } */
/* #define PS3_KEY_NP_OMAC_KEY_2  { 16 bytes } */
/* #define PS3_KEY_NP_KLIC_FREE   { 16 bytes } */
/* #define PS3_KEY_NP_PSX_KEY     { 16 bytes } */
/* #define PS3_KEY_NP_PSP_KEY_1   { 16 bytes } */
/* #define PS3_KEY_NP_PSP_KEY_2   { 16 bytes } */
/* #define PS3_KEY_PS3_GPKG_KEY   { 16 bytes } */
/* #define PS3_KEY_PSP_PKG_KEY    { 16 bytes } */

#endif
