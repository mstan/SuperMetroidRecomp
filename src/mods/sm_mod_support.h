/* Shared plumbing for Super Metroid gameplay mod plugins.
 *
 * Plugins are selected by packages under mods/preloaded (snesrecomp
 * docs/MOD_PACKAGES.md) and run against the loaded image -- the original or
 * one the engine built from it in memory: behaviour is reimplemented here,
 * never taken from a patched ROM.
 *
 * Every feature is one engine feature group (snesrecomp mod_group.h): its
 * hooks, operand values, the original routines it assumes or mirrors, the
 * fixed-address ROM data it reads and the RAM it writes. The engine decides
 * from those declarations whether the feature can run on the loaded image and
 * keeps deciding after image edits; a feature that is off says why in one line
 * and comes back by itself when its checks hold again. Nothing here refuses a
 * feature because the loaded image was changed: only failed checks do.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mod_group.h"
#include "mod_operand.h"

/* The committed value of a manifest option, or `fallback` when the runtime
 * has none (feature disabled, option absent). Writes into `out` and returns
 * it. */
typedef struct SmModValue { char text[128]; } SmModValue;
const char *SmModOption(SmModValue *out, const char *package, const char *feature,
                        const char *option, const char *fallback);

/* A boolean option: true when its committed value is "true". */
bool SmModOptionBool(const char *package, const char *feature,
                     const char *option, bool fallback);
/* A boolean switch that arms a unit of its own: true when the catalog offers
 * it and its committed value (the manifest default unless the player changed
 * it) is "true". A switch the catalog does not offer is OFF: a derived
 * title's catalog may leave out the fixes that do not run on its image. */
bool SmModSwitch(const char *package, const char *feature, const char *option);

/* One feature unit (see mod_group.h for what each list means). */
typedef struct SmModUnit {
  const char *name;
  const uint32_t *hooks; size_t hook_count;
  const uint32_t *operands; const uint16_t *values; size_t operand_count;
  const uint32_t *routines; size_t routine_count;
  const SnesModDataRange *data; size_t data_count;
  const SnesModRamRange *scratch; size_t scratch_count;
  const SnesModRamRange *state; size_t state_count;
  /* Written with the unit's live state on every transition (and false on
   * reset). Callbacks, input transforms and overlays gate on it, so a unit
   * that is off never acts -- not even through a hook another unit shares. */
  bool *live;
  /* Optional: runs after `live` was written; unwinds in-flight state when
   * the unit goes off. */
  void (*on_change)(bool live, const char *reason);
  /* Optional: the configuration in a few words ("2x", "15 sites"); the run
   * report shows it with the unit when the unit is on. Original code relied
   * on at sites no certified routine covers comes from sm_site_code.h. */
  const char *summary;
  /* Optional: units (by name) this one cannot run without; it is on only
   * while each of them is requested and holds (mod_group.h `needs`). */
  const char *const *needs; size_t need_count;
  /* Optional: undoes in-flight state of this unit that a restored snapshot
   * brought back while the unit is off (mod_group.h `unwind_restored`). For
   * units whose state is saved; on_change is not called for a restore. */
  void (*unwind_restored)(void);
} SmModUnit;

/* Request the unit (redefine by name). Returns its group id, or -1 when the
 * table is full (reported). The unit is decided at once when a machine
 * exists, otherwise when it starts. An undeclared hook/operand is a build
 * defect: the unit stays off with that reason. */
int SmModArmUnit(const SmModUnit *unit);
/* Hooks-only form; `live` may be NULL. */
int SmModArmHooksLive(const char *name, const uint32_t *pcs, size_t count, bool *live);
/* Withdraw a unit requested by name (no-op when absent). */
void SmModWithdrawUnit(const char *name);
/* Describe a requested unit's configuration in a few words (printf-style);
 * the run report shows it with the unit while the unit is on. */
void SmModSummary(const char *name, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
/* Is the unit requested under `name` live now? */
bool SmModUnitLive(const char *name);
/* Why it is off ("" when live or never requested). */
const char *SmModUnitReason(const char *name);

/* One word of the loaded ROM image at a LoROM bus address ($8000-$FFFF),
 * or 0 outside the image. */
uint16_t SmModReadRom16(uint32_t snes_addr);
