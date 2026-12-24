/* Every Super Metroid mod site against the REAL source certificate this build
 * generated (tests/sm_source_cover_fixture.py), through the engine's real
 * coverage lookup (snesrecomp runner/src/program_source_cover.c), which
 * mod_group uses to judge a feature's sites:
 *
 *   - every hook and operand site is covered by a certified routine, or the
 *     original code around it is declared in src/mods/sm_site_code.c (and a
 *     declared site must really be uncovered: no stale declarations);
 *   - sites deep inside the generator's merged instruction ranges are found
 *     (speed ball 51 bytes into Samus_HandleExtraRunspeedX, bomb limit,
 *     damage/health multipliers, shot blocks, space jump);
 *   - a byte change is attributed to the right routines' own bytes: a
 *     palette edit at $9B:9402 touches nothing direct missile relies on;
 *     the speed-ball operand byte $90:9774 is speed ball's own routine;
 *     $86:EFE2 (a byte an image may change) is inside the declared code
 *     around the item-magnet hook.
 * No ROM bytes are involved: only generator output and the declarations. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "program_sources.h"
#include "sm_site_code.h"
#include "sm_source_cover_fixture.h"

static uint32_t lorom(uint32_t pc24) { return ((pc24 >> 16) & 0x7F) * 0x8000u + (pc24 & 0x7FFF); }

static SnesSourceCoverIndex *g_index;

static unsigned cover(uint32_t pc24, uint32_t *out, unsigned cap) {
  return snes_source_cover_lookup(g_index, pc24, lorom(pc24), out, cap);
}

static bool declared(uint32_t pc24) {
  SnesModDataRange r[8];
  size_t n = 0;
  (void)SmSiteCodeCollect(&pc24, 1, r, &n, 8);
  for (size_t i = 0; i < n; ++i)
    if (lorom(pc24) >= lorom(r[i].pc24) && lorom(pc24) - lorom(r[i].pc24) < r[i].length) return true;
  return false;
}

/* Does node own the image byte at `offset` (one of its certified spans)? */
static bool owns(uint32_t node, uint32_t offset) {
  const SnesSourceNode *n = kSmTestSources.nodes + node;
  for (uint32_t j = 0; j < n->span_count; ++j) {
    const SnesSourceSpan *s = kSmTestSources.spans + kSmTestSources.node_spans[n->span_start + j];
    if (offset >= s->offset && offset - s->offset < s->length) return true;
  }
  return false;
}

/* Would a change of the byte at `offset` turn a feature at site/routine pc24
 * off (some covering routine owns that byte)? */
static bool touches(uint32_t pc24, bool site, uint32_t offset) {
  uint32_t nodes[64];
  unsigned n = site ? cover(pc24, nodes, 64)
                    : snes_source_cover_lookup(g_index, pc24, UINT32_MAX, nodes, 64);
  assert(n <= 64);
  for (unsigned i = 0; i < n; ++i) if (owns(nodes[i], offset)) return true;
  return false;
}

static bool covered_by(uint32_t pc24, const char *prefix) {
  uint32_t nodes[64];
  unsigned n = cover(pc24, nodes, 64);
  for (unsigned i = 0; i < n && i < 64; ++i) {
    const char *name = kSmTestSources.nodes[nodes[i]].name;
    if (name && !strncmp(name, prefix, strlen(prefix))) return true;
  }
  return false;
}

int main(void) {
  g_index = snes_source_cover_index_build(&kSmTestSources);
  assert(g_index);

  /* Every site covered or declared; declarations not stale. */
  unsigned covered = 0, by_declaration = 0, failures = 0;
  for (unsigned i = 0; i < kSmTestSiteCount; ++i) {
    uint32_t nodes[4];
    uint32_t pc = kSmTestSites[i].pc24;
    unsigned n = cover(pc, nodes, 4);
    bool listed = false;
    for (size_t k = 0; k < kSmSiteCodeCount; ++k)
      listed |= ((kSmSiteCode[k].site ^ pc) & 0x7FFFFF) == 0;
    if (n) {
      ++covered;
      if (listed) { fprintf(stderr, "stale sm_site_code entry: $%06X (%s) is certified\n", pc, kSmTestSites[i].hook); ++failures; }
    } else if (declared(pc)) {
      ++by_declaration;
    } else {
      fprintf(stderr, "uncovered site without declared code: $%06X (%s)\n", pc, kSmTestSites[i].hook);
      ++failures;
    }
  }
  for (size_t k = 0; k < kSmSiteCodeCount; ++k) {
    bool known = false;
    for (unsigned i = 0; i < kSmTestSiteCount && !known; ++i)
      known = ((kSmTestSites[i].pc24 ^ kSmSiteCode[k].site) & 0x7FFFFF) == 0;
    if (!known) { fprintf(stderr, "sm_site_code entry $%06X is not a mod site\n", kSmSiteCode[k].site); ++failures; }
  }
  printf("%u sites: %u covered by certified routines, %u by declared original code\n",
         kSmTestSiteCount, covered, by_declaration);
  assert(failures == 0);

  /* Deep inside merged ranges (the old 3-byte look-back missed all of these). */
  static const uint32_t kDeep[] = {0x909771, 0x90A488, 0xA0A54C, 0x938148, 0xA98D6D,
                                   0x90BFCF, 0x90C017, 0x90C039, 0x949527, 0x94953E};
  for (size_t i = 0; i < sizeof(kDeep) / sizeof(kDeep[0]); ++i) {
    uint32_t nodes[4];
    assert(cover(kDeep[i], nodes, 4) > 0);
  }
  assert(covered_by(0x909771, "Samus_HandleExtraRunspeedX"));

  /* Byte attribution. */
  assert(touches(0x909771, true, lorom(0x909774)));          /* speed ball's own routine */
  for (uint32_t b = 0; b < 30; ++b) {                         /* the palette-only patch */
    uint32_t at = lorom(0x9B9402) + b;
    assert(!touches(0x90DD3D, true, at) && !touches(0x90DD5F, true, at));
    assert(!touches(0x9BC4F0, false, at));
  }
  assert(declared(0x86EFE0));
  {
    SnesModDataRange r[4]; size_t n = 0;
    static const uint32_t magnet = 0x86EFE0;
    assert(SmSiteCodeCollect(&magnet, 1, r, &n, 4) && n == 1);
    assert(lorom(0x86EFE2) >= lorom(r[0].pc24) && lorom(0x86EFE2) < lorom(r[0].pc24) + r[0].length);
  }
  snes_source_cover_index_free(g_index);
  puts("sm source cover: every mod site certified or declared");
  return 0;
}
