/* Original code that Super Metroid mod sites rely on where no certified
 * routine of the generated source certificate covers the site.
 *
 * The engine judges a feature's sites by the certified routines covering them
 * (snesrecomp program_sources.h snes_program_sources_code_state). A few hook
 * sites sit in code the certificate does not cover (interpreter-only routine
 * bodies, see tests/sm_source_cover_test.c which checks this table against the
 * real generated certificate). For those the feature declares the routine's
 * bytes as original code it relies on (mod_group.h SnesModGroupDecl.code);
 * the engine compares them with the verified original. SmModArmUnit adds the
 * ranges for every site of a unit automatically. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "mod_group.h"

typedef struct SmSiteCode {
  uint32_t site;        /* hook/operand pc24 (bank bit 7 ignored) */
  uint32_t pc24;        /* routine entry */
  uint32_t length;      /* routine bytes from entry, as recomp/bankXX.cfg */
  const char *routine;
} SmSiteCode;

extern const SmSiteCode kSmSiteCode[];
extern const size_t kSmSiteCodeCount;

/* Append the original-code ranges the given sites rely on to out[*n..cap),
 * each range once. Returns false when `cap` was too small. */
bool SmSiteCodeCollect(const uint32_t *sites, size_t count, SnesModDataRange *out, size_t *n, size_t cap);
